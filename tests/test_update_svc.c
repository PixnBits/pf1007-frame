#define _GNU_SOURCE
#include "config.h"
#include "src/net/ca.h"
#include "src/net/clock.h"
#include "src/net/log.h"
#include "src/update/fetch.h"
#include "src/update/pubkey.h"
#include "src/update/service.h"
#include "src/net/netjob.h"
#include "src/net/netup.h"
#include "src/sources/synology.h"
#include "tests/mock_net.h"
#include "tests/tmp_sweep.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mbedtls/base64.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "tests/upd_low_s.h"

static int *g_n;
static int *g_fail;

static char g_fetch_log[4096];
static size_t g_fetch_log_n;

static void on_fetch_log(const char *line, void *ud) {
    size_t n;
    (void)ud;
    if (!line) return;
    n = strlen(line);
    if (g_fetch_log_n + n + 2 >= sizeof g_fetch_log) return;
    memcpy(g_fetch_log + g_fetch_log_n, line, n);
    g_fetch_log_n += n;
    g_fetch_log[g_fetch_log_n++] = '\n';
    g_fetch_log[g_fetch_log_n] = 0;
}

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *const k_hosts[] = {
    "qc.test.local", "assets.test.local", "objects.test.local", NULL
};

static const char *k_leaf[3] = {
    "zImage", "sun8i-a33-pf1007-emmc.dtb", "uInitrd"
};

static time_t g_now;

static time_t hook_now(void) { return g_now; }

static int hook_set(time_t t) {
    g_now = t;
    return 0;
}

static int rng_cb(void *ud, unsigned char *buf, size_t n) {
    (void)ud;
    return pf_random(buf, n);
}

static int make_p256(mbedtls_pk_context *pk) {
    const mbedtls_pk_info_t *info;
    mbedtls_ecp_keypair *ec;
    int rc;
    mbedtls_pk_init(pk);
    info = mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY);
    if (!info) return -1;
    rc = mbedtls_pk_setup(pk, info);
    if (rc != 0) return rc;
    ec = mbedtls_pk_ec(*pk);
    if (!ec) return -1;
    return mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, ec, rng_cb, NULL);
}

static int write_file(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < n) {
        ssize_t w = write(fd, (const char *)data + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    return close(fd) == 0 ? 0 : -1;
}

static int read_file(const char *path, unsigned char *dst, size_t cap, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < cap) {
        ssize_t r = read(fd, dst + off, cap - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    if (n) *n = off;
    return 0;
}

static int ensure_dir(const char *path) {
    if (mkdir(path, 0700) == 0 || errno == EEXIST) return 0;
    return -1;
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

static int sha_buf(const void *p, size_t n, unsigned char out[32]) {
    return mbedtls_sha256((const unsigned char *)p, n, out, 0);
}

static int sign_slot(mbedtls_pk_context *sk, char slot, const void *msg, size_t n,
                     unsigned char *sig, size_t *sig_len) {
    unsigned char hash[32];
    int rc;
    if (pf_upd_hash_update(slot, msg, n, hash) != 0) return -1;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int sign_ks(mbedtls_pk_context *sk, const void *msg, size_t n, unsigned char *sig,
                   size_t *sig_len) {
    unsigned char hash[32];
    int rc = pf_upd_hash_keyset(msg, n, hash);
    if (rc != 0) return rc;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int spki_b64(mbedtls_pk_context *pk, char *dst, size_t cap) {
    unsigned char der[256];
    unsigned char b64[400];
    size_t olen = 0;
    int n = mbedtls_pk_write_pubkey_der(pk, der, sizeof der);
    if (n <= 0) return -1;
    if (mbedtls_base64_encode(b64, sizeof b64, &olen, der + sizeof der - n, (size_t)n) != 0)
        return -1;
    if (olen + 1 > cap) return -1;
    memcpy(dst, b64, olen);
    dst[olen] = 0;
    return 0;
}

static int write_pem(mbedtls_pk_context *pk, const char *path) {
    unsigned char pem[512];
    int n = mbedtls_pk_write_pubkey_pem(pk, pem, sizeof pem);
    if (n != 0) return -1;
    return write_file(path, pem, strlen((char *)pem));
}

static int sha_file_path(const char *path, unsigned char dig[32]) {
    unsigned char buf[8192];
    size_t n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long sz = ftell(f);
    if (sz < 0 || sz > (long)sizeof buf) {
        fclose(f);
        return -1;
    }
    rewind(f);
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        return -1;
    }
    fclose(f);
    n = (size_t)sz;
    return sha_buf(buf, n, dig);
}

static void arm_ca(const char *path) {
    unsigned char dig[32];
    if (sha_file_path(path, dig) != 0) {
        pf_ca_test_hook(NULL, NULL, 0);
        return;
    }
    pf_ca_test_hook(path, dig, 1);
}

struct release {
    char man[2048];
    size_t man_n;
    unsigned char sig[128];
    size_t sig_n;
    unsigned char pay[3][32];
    size_t pay_n[3];
    unsigned char sha[32];
};

static int build_release(struct release *r, mbedtls_pk_context *sk, uint32_t build, uint32_t min_from,
                         int flip_sig, int flip_pay) {
    unsigned char dig[3][32];
    char hex[3][65];
    const char *text[3] = {"new-zImage-payload", "new-dtb-payload!!", "new-uInitrd-pay"};
    int i, k;
    memset(r, 0, sizeof *r);
    for (i = 0; i < 3; i++) {
        r->pay_n[i] = strlen(text[i]);
        memcpy(r->pay[i], text[i], r->pay_n[i]);
        if (flip_pay && i == 0) r->pay[i][0] ^= 0x5a;
        if (sha_buf(r->pay[i], r->pay_n[i], dig[i]) != 0) return -1;
        if (flip_pay && i == 0) r->pay[i][0] ^= 0x5a;
        hex32(dig[i], hex[i]);
    }
    k = snprintf(r->man, sizeof r->man,
                 "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=%u\nissued_at=1700000000\n"
                 "min_from=%u\ntag=v1.2.3\n"
                 "file zImage %s %llu pf1007-b%u-zImage\n"
                 "file sun8i-a33-pf1007-emmc.dtb %s %llu pf1007-b%u-sun8i-a33-pf1007-emmc.dtb\n"
                 "file uInitrd %s %llu pf1007-b%u-uInitrd\n",
                 build, min_from, hex[0], (unsigned long long)r->pay_n[0], build, hex[1],
                 (unsigned long long)r->pay_n[1], build, hex[2], (unsigned long long)r->pay_n[2],
                 build);
    if (k < 0 || (size_t)k >= sizeof r->man) return -1;
    r->man_n = (size_t)k;
    if (sha_buf(r->man, r->man_n, r->sha) != 0) return -1;
    if (sign_slot(sk, 'b', r->man, r->man_n, r->sig, &r->sig_n) != 0) return -1;
    if (r->sig_n == 0 || r->sig_n > sizeof r->sig) return -1;
    if (flip_sig) r->sig[0] ^= 0x01;
    return 0;
}

static int build_release_ks(struct release *r, mbedtls_pk_context *sk, uint32_t build,
                            uint32_t ksnum) {
    unsigned char dig[3][32];
    char hex[3][65];
    const char *text[3] = {"new-zImage-payload", "new-dtb-payload!!", "new-uInitrd-pay"};
    int i, k;
    memset(r, 0, sizeof *r);
    for (i = 0; i < 3; i++) {
        r->pay_n[i] = strlen(text[i]);
        memcpy(r->pay[i], text[i], r->pay_n[i]);
        if (sha_buf(r->pay[i], r->pay_n[i], dig[i]) != 0) return -1;
        hex32(dig[i], hex[i]);
    }
    k = snprintf(r->man, sizeof r->man,
                 "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=%u\nissued_at=1700000000\n"
                 "min_from=1\ntag=v1.2.3\nkeyset=%u\n"
                 "file zImage %s %llu pf1007-b%u-zImage\n"
                 "file sun8i-a33-pf1007-emmc.dtb %s %llu pf1007-b%u-sun8i-a33-pf1007-emmc.dtb\n"
                 "file uInitrd %s %llu pf1007-b%u-uInitrd\n",
                 build, ksnum, hex[0], (unsigned long long)r->pay_n[0], build, hex[1],
                 (unsigned long long)r->pay_n[1], build, hex[2], (unsigned long long)r->pay_n[2],
                 build);
    if (k < 0 || (size_t)k >= sizeof r->man) return -1;
    r->man_n = (size_t)k;
    if (sha_buf(r->man, r->man_n, r->sha) != 0) return -1;
    if (sign_slot(sk, 'b', r->man, r->man_n, r->sig, &r->sig_n) != 0) return -1;
    if (r->sig_n == 0 || r->sig_n > sizeof r->sig) return -1;
    return 0;
}

static void rel_clear(pf_mock_release *r) {
    int i;
    memset(r, 0, sizeof *r);
    r->on = 1;
    for (i = 0; i < PF_MOCK_REL_ROUTES; i++) {
        r->route[i].stall_after = -1;
        r->route[i].truncate_at = -1;
    }
}

static int add_route(pf_mock_release *r, const char *path, int kind, int status, const char *loc,
                     const unsigned char *body, int body_len) {
    pf_mock_rel_route *rt;
    if (r->n_routes >= PF_MOCK_REL_ROUTES) return -1;
    rt = &r->route[r->n_routes++];
    if (snprintf(rt->path, sizeof rt->path, "%s", path) >= (int)sizeof rt->path) return -1;
    rt->kind = kind;
    rt->status = status;
    if (loc && snprintf(rt->location, sizeof rt->location, "%s", loc) >= (int)sizeof rt->location)
        return -1;
    rt->body = body;
    rt->body_len = body_len;
    rt->stall_after = -1;
    rt->truncate_at = -1;
    return 0;
}

static void arm_good(pf_mock *m, struct release *rb) {
    pf_mock_release rel;
    char path[160], loc[384], asset[96];
    const char *bodyp[3] = {"/b/z", "/b/d", "/b/u"};
    int port = pf_mock_https_port(m);
    int i;
    rel_clear(&rel);
    snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.txt");
    snprintf(loc, sizeof loc, "https://assets.test.local:%d/b/man", port);
    add_route(&rel, path, 1, 302, loc, NULL, 0);
    add_route(&rel, "/b/man", 2, 200, NULL, (const unsigned char *)rb->man, (int)rb->man_n);
    snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.b.sig");
    snprintf(loc, sizeof loc, "https://assets.test.local:%d/b/sig", port);
    add_route(&rel, path, 1, 302, loc, NULL, 0);
    add_route(&rel, "/b/sig", 2, 200, NULL, rb->sig, (int)rb->sig_n);
    for (i = 0; i < 3; i++) {
        snprintf(asset, sizeof asset, "pf1007-b7-%s", k_leaf[i]);
        snprintf(path, sizeof path, "/r/p/releases/download/v1.2.3/%s", asset);
        snprintf(loc, sizeof loc, "https://objects.test.local:%d%s", port, bodyp[i]);
        add_route(&rel, path, 1, 302, loc, NULL, 0);
        add_route(&rel, bodyp[i], 2, 200, NULL, rb->pay[i], (int)rb->pay_n[i]);
    }
    pf_mock_set_release(m, &rel);
}

static void arm_direct(pf_mock *m, struct release *rb, int man_status, int with_sig, int with_pay,
                       int trunc_at, int grow) {
    pf_mock_release rel;
    char path[160], asset[96];
    int i;
    rel_clear(&rel);
    snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.txt");
    if (man_status == 200)
        add_route(&rel, path, 2, 200, NULL, (const unsigned char *)rb->man, (int)rb->man_n);
    else
        add_route(&rel, path, 0, man_status, NULL, NULL, 0);
    if (with_sig) {
        snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.b.sig");
        add_route(&rel, path, 2, 200, NULL, rb->sig, (int)rb->sig_n);
    }
    if (with_pay) {
        for (i = 0; i < 3; i++) {
            int len = (int)rb->pay_n[i];
            snprintf(asset, sizeof asset, "pf1007-b7-%s", k_leaf[i]);
            snprintf(path, sizeof path, "/r/p/releases/download/v1.2.3/%s", asset);
            add_route(&rel, path, 2, 200, NULL, rb->pay[i], grow && i == 0 ? len + 8 : len);
            if (trunc_at >= 0 && i == 0) rel.route[rel.n_routes - 1].truncate_at = trunc_at;
        }
    }
    pf_mock_set_release(m, &rel);
}

static void arm_keyset(pf_mock *m, struct release *rb, const unsigned char *kst, int kst_n,
                       const unsigned char *kss, int kss_n) {
    pf_mock_release rel;
    char path[160], asset[96];
    int i;
    rel_clear(&rel);
    snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.txt");
    add_route(&rel, path, 2, 200, NULL, (const unsigned char *)rb->man, (int)rb->man_n);
    snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.b.sig");
    add_route(&rel, path, 2, 200, NULL, rb->sig, (int)rb->sig_n);
    if (kst && kst_n > 0) {
        snprintf(path, sizeof path, "/r/p/releases/latest/download/update-keyset.txt");
        add_route(&rel, path, 2, 200, NULL, kst, kst_n);
        snprintf(path, sizeof path, "/r/p/releases/latest/download/update-keyset.sig");
        add_route(&rel, path, 2, 200, NULL, kss, kss_n);
    }
    for (i = 0; i < 3; i++) {
        snprintf(asset, sizeof asset, "pf1007-b7-%s", k_leaf[i]);
        snprintf(path, sizeof path, "/r/p/releases/download/v1.2.3/%s", asset);
        add_route(&rel, path, 2, 200, NULL, rb->pay[i], (int)rb->pay_n[i]);
    }
    pf_mock_set_release(m, &rel);
}

static void fill_fetch(pf_upd_fetch_cfg *c, pf_mock *m, const char *resolv, const char *dir,
                       const char *floor, const char *pub, const char *build) {
    memset(c, 0, sizeof *c);
    c->update_dir = dir;
    c->floor_dir = floor;
    c->pubkey_path = pub;
    c->build_file = build;
    c->host = "qc.test.local";
    c->port = pf_mock_https_port(m);
    c->allow_hosts = k_hosts;
    c->repo = "r/p";
    c->resolv_path = resolv;
    c->connect_ms = 5000;
    c->read_ms = 5000;
    c->manifest_total_ms = 15000;
    c->payload_total_ms = 20000;
    c->target_slot = 'b';
}

static int rejected_is(const char *dir, const unsigned char sha[32]) {
    char path[512], hex[65], buf[80];
    size_t n = 0;
    hex32(sha, hex);
    snprintf(path, sizeof path, "%s/rejected", dir);
    if (read_file(path, (unsigned char *)buf, sizeof buf, &n) != 0) return 0;
    return n == 65 && memcmp(buf, hex, 64) == 0 && buf[64] == '\n';
}

static int rejected_absent(const char *dir) {
    char path[512];
    snprintf(path, sizeof path, "%s/rejected", dir);
    return access(path, F_OK) != 0;
}

static int idle_yes(void) { return 1; }

static int tiny_free(const char *path, uint64_t *free_bytes) {
    (void)path;
    *free_bytes = 100;
    return 0;
}

enum { W_UNSUP = 1, W_DIS, W_TAP, W_INST, W_ROLL, W_NOW, W_GOOD, W_OFFNOW, W_OFFKEEP };

static struct {
    int mode;
    int n;
    int ms0, ms1;
    int st0, st1;
    int err;
    int64_t lc0;
    int installs;
    int done;
} gw;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;

static int on_reboot(void *ctx) {
    int *n = ctx;
    if (n) (*n)++;
    return 0;
}

static void signal_done(void) {
    pthread_mutex_lock(&g_mu);
    gw.done = 1;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

static void on_wait(int ms) {
    pf_update_status_t st;
    int n;
    memset(&st, 0, sizeof st);
    pf_update_status(&st);
    n = ++gw.n;
    if (n == 1) {
        gw.ms0 = ms;
        gw.st0 = st.state;
        gw.err = st.error;
        gw.lc0 = st.last_check;
    } else if (n == 2) {
        gw.ms1 = ms;
        gw.st1 = st.state;
        gw.err = st.error;
    }
    if ((gw.mode == W_NOW || gw.mode == W_GOOD || gw.mode == W_ROLL || gw.mode == W_OFFNOW) &&
        n == 1) {
        if (gw.mode == W_ROLL)
            pf_update_clear_rollback();
        else
            pf_update_check_now();
        return;
    }
    pf_update_test_cancel();
    signal_done();
}

static int wait_svc(void) {
    struct timespec ts;
    int ok;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 60;
    pthread_mutex_lock(&g_mu);
    while (!gw.done) {
        if (pthread_cond_timedwait(&g_cv, &g_mu, &ts) == ETIMEDOUT) break;
    }
    ok = gw.done;
    pthread_mutex_unlock(&g_mu);
    if (!ok) pf_update_test_cancel();
    pf_update_service_stop();
    return ok;
}

static int hist_seq(int a, int b, int c) {
    int h[32], n = 0, i;
    pf_update_test_history(h, 32, &n);
    for (i = 0; i + 2 < n; i++) {
        if (h[i] == a && h[i + 1] == b && h[i + 2] == c) return 1;
    }
    return 0;
}

static int hist_has(int state) {
    int h[32], n = 0, i;
    pf_update_test_history(h, 32, &n);
    for (i = 0; i < n; i++)
        if (h[i] == state) return 1;
    return 0;
}

static int hist_count(int state) {
    int h[32], n = 0, i, c = 0;
    pf_update_test_history(h, 32, &n);
    for (i = 0; i < n; i++)
        if (h[i] == state) c++;
    return c;
}

static int64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int wait_state(int want, int timeout_ms) {
    int64_t t0 = mono_ms();
    while (mono_ms() - t0 < timeout_ms) {
        pf_update_status_t st;
        memset(&st, 0, sizeof st);
        pf_update_status(&st);
        if (st.state == want) return 1;
        usleep(20000);
    }
    return 0;
}

static int wait_hist_count(int state, int min_count, int timeout_ms) {
    int64_t t0 = mono_ms();
    while (mono_ms() - t0 < timeout_ms) {
        if (hist_count(state) >= min_count) return 1;
        usleep(20000);
    }
    return 0;
}

static void write_build(const char *path, unsigned n) {
    char b[64];
    int k = snprintf(b, sizeof b, "PF_BUILD_NUM=%u\n", n);
    if (k > 0) write_file(path, b, (size_t)k);
}

static int subdir(char *dst, size_t n, const char *root, const char *name) {
    int k = snprintf(dst, n, "%s/%s", root, name);
    if (k < 0 || (size_t)k >= n) return -1;
    return ensure_dir(dst);
}

static void test_netjob_and_cancel(void) {
    pf_sy_cfg cfg;
    int i;
    unsigned char pw[sizeof cfg.password];
    CHECK(pf_netjob_busy() == 0);
    CHECK(pf_netjob_trylock() == 0);
    CHECK(pf_netjob_busy() == 1);
    CHECK(pf_netjob_trylock() == -1);
    CHECK(pf_netjob_busy() == 1);
    memset(&cfg, 0, sizeof cfg);
    memset(cfg.password, 'Z', sizeof cfg.password - 1);
    cfg.cancel = idle_yes;
    CHECK(pf_synology_sync_once(&cfg) == PF_SY_CANCELLED);
    for (i = 0; i < (int)sizeof cfg.password; i++) pw[i] = (unsigned char)cfg.password[i];
    CHECK(pw[0] == 0);
    for (i = 0; i < (int)sizeof cfg.password; i++) CHECK(cfg.password[i] == 0);
    pf_netjob_unlock();
    CHECK(pf_netjob_busy() == 0);
}

static void one_case_dir(const char *root, const char *name, char *dir, size_t n) {
    CHECK(subdir(dir, n, root, name) == 0);
}

void test_update_svc(int *n, int *fail) {
    char root[384], resolv[512], floor[512], pub[512], pub2[512], place[512];
    char saved_cfg[512], saved_tz[128];
    const char *tz;
    int had_tz = 0;
    mbedtls_pk_context sk, sk2;
    pf_mock *mock = NULL;
    pf_mock_opt opt;
    struct release rel;
    unsigned char jitter[8];
    uint32_t day;
    int have1 = 0, have2 = 0;
    g_n = n;
    g_fail = fail;
    snprintf(saved_cfg, sizeof saved_cfg, "%s", pf_config_dir());
    tz = getenv("TZ");
    if (tz) {
        snprintf(saved_tz, sizeof saved_tz, "%s", tz);
        had_tz = 1;
    }
    setenv("TZ", "UTC", 1);
    tzset();
    memset(&sk, 0, sizeof sk);
    memset(&sk2, 0, sizeof sk2);
    /* 09:30 UTC two days after the build epoch is 02:30 in America/Phoenix,
       the product default when time.txt has no zone token. The epoch is the
       head commit time, so a fixed calendar date would fall behind it. */
    g_now = (time_t)(((long long)PF_SOURCE_DATE_EPOCH / 86400 + 2) * 86400 + 9 * 3600 + 1800);
    pf_clock_test_hooks(hook_now, hook_set);
    pf_clock_test_set_trusted(0);
    pf_update_test_idle_hook(idle_yes);
    pf_update_test_input_age(PF_UPD_TOUCH_IDLE_MS);
    test_netjob_and_cancel();
    if (pf_tmp_template(root, sizeof root, "pf1007-upd-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        goto out;
    }
    CHECK(make_p256(&sk) == 0);
    have1 = 1;
    CHECK(make_p256(&sk2) == 0);
    have2 = 1;
    snprintf(pub, sizeof pub, "%s/pub.pem", root);
    snprintf(pub2, sizeof pub2, "%s/other.pem", root);
    snprintf(place, sizeof place, "%s/place.pem", root);
    snprintf(floor, sizeof floor, "%s/floor", root);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
    CHECK(write_pem(&sk, pub) == 0);
    CHECK(write_pem(&sk2, pub2) == 0);
    CHECK(write_file(place, PF_UPD_KEY_PLACEHOLDER "\n", sizeof PF_UPD_KEY_PLACEHOLDER) == 0);
    CHECK(ensure_dir(floor) == 0);
    CHECK(build_release(&rel, &sk, 7, 1, 0, 0) == 0);
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = "pw";
    opt.sid = "sid";
    opt.fail_list_offset = -1;
    opt.sntp_mode = 4;
    opt.sntp_stratum = 1;
    opt.sntp_unix = g_now;
    if (pf_mock_start(&mock, root, &opt) != 0) {
        CHECK(0);
        goto out;
    }
    {
        char body[64];
        int kn = snprintf(body, sizeof body, "nameserver 127.0.0.1:%d\n", pf_mock_dns_port(mock));
        CHECK(kn > 0 && write_file(resolv, body, (size_t)kn) == 0);
    }
    arm_ca(pf_mock_ca_path(mock));
    pf_net_test_paths(resolv, NULL);
    day = (uint32_t)(g_now / 86400);
    memset(jitter, 0, sizeof jitter);
    jitter[4] = (unsigned char)day;
    jitter[5] = (unsigned char)(day >> 8);
    jitter[6] = (unsigned char)(day >> 16);
    jitter[7] = (unsigned char)(day >> 24);
    pf_update_test_jitter(jitter);

    /* Untrusted clock: no accept. */
    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "clock", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_good(mock, &rel);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_CLOCK);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 0);
    }
    pf_clock_test_set_trusted(1);

    /* Lock held: busy, still no accept. */
    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "busy", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        pf_mock_reset_stats(mock);
        CHECK(pf_netjob_trylock() == 0);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_BUSY);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 0);
        pf_netjob_unlock();
    }

    /* Good update through the allowlisted second host. */
    {
        char dir[512], buildp[512], path[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        unsigned char got[4096];
        size_t gn = 0;
        int phases[4], np = 0;
        one_case_dir(root, "good", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_good(mock, &rel);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        fc.phase = NULL;
        {
            /* phase pointer is set below via a file-scope recorder */
        }
        (void)phases;
        (void)np;
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_OK);
        CHECK(fr.staged == 1);
        CHECK(fr.build == 7);
        CHECK(strcmp(fr.version, "1.2.3") == 0);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 10);
        CHECK(st.hit_rel == 10);
        CHECK(st.hit_rel_body == 5);
        snprintf(path, sizeof path, "%s/staged/READY", dir);
        CHECK(read_file(path, got, sizeof got, &gn) == 0 && gn == 2 && got[0] == '1' && got[1] == '\n');
        snprintf(path, sizeof path, "%s/staged/zImage", dir);
        CHECK(read_file(path, got, sizeof got, &gn) == 0 && gn == rel.pay_n[0] &&
              memcmp(got, rel.pay[0], gn) == 0);
        snprintf(path, sizeof path, "%s/tmp/zImage", dir);
        CHECK(access(path, F_OK) != 0);
        snprintf(path, sizeof path, "%s/staged/update-manifest.txt", dir);
        CHECK(read_file(path, got, sizeof got, &gn) == 0 && gn == rel.man_n &&
              memcmp(got, rel.man, gn) == 0);
    }

    /* Manifest bad signature, then the rejected marker blocks the payload. */
    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        struct release bad;
        CHECK(build_release(&bad, &sk, 7, 1, 1, 0) == 0);
        one_case_dir(root, "badsig", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &bad, 200, 1, 1, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_BADSIG);
        CHECK(rejected_is(dir, bad.sha));
        pf_mock_reset_stats(mock);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_REJECTED);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 1);
        CHECK(st.hit_rel == 1);
        CHECK(st.hit_rel_body == 1);
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "wrongkey", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 200, 1, 1, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub2, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_BADSIG);
        CHECK(rejected_is(dir, rel.sha));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.hit_rel_body == 2);
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "place", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 200, 1, 1, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, place, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_NOKEY);
        CHECK(rejected_absent(dir));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 0 && st.hit_rel == 0 && st.hit_rel_body == 0);
    }

    {
        char dir[512], buildp[512], path[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "space", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 200, 1, 1, -1, 0);
        pf_mock_reset_stats(mock);
        pf_update_test_space_free(tiny_free);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_SPACE);
        pf_update_test_space_free(NULL);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.hit_rel_body == 2);
        snprintf(path, sizeof path, "%s/staged/zImage", dir);
        CHECK(access(path, F_OK) != 0);
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        struct release bad;
        CHECK(build_release(&bad, &sk, 7, 1, 0, 1) == 0);
        one_case_dir(root, "hash", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &bad, 200, 1, 1, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_HASH);
        CHECK(rejected_is(dir, bad.sha));
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        unsigned char big[40];
        struct release grown;
        CHECK(build_release(&grown, &sk, 7, 1, 0, 0) == 0);
        memset(big, 0, sizeof big);
        memcpy(big, grown.pay[0], grown.pay_n[0]);
        memset(big + grown.pay_n[0], 'X', 8);
        memcpy(grown.pay[0], big, grown.pay_n[0]);
        one_case_dir(root, "size", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &grown, 200, 1, 1, -1, 1);
        /* grow sends pay_n+8 but the buffer is only pay_n. Point the first
           payload route at `big` by re-arming that one route body. */
        {
            pf_mock_release routes;
            char path[160], asset[96];
            int i;
            rel_clear(&routes);
            snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.txt");
            add_route(&routes, path, 2, 200, NULL, (const unsigned char *)grown.man, (int)grown.man_n);
            snprintf(path, sizeof path, "/r/p/releases/latest/download/update-manifest.b.sig");
            add_route(&routes, path, 2, 200, NULL, grown.sig, (int)grown.sig_n);
            for (i = 0; i < 3; i++) {
                snprintf(asset, sizeof asset, "pf1007-b7-%s", k_leaf[i]);
                snprintf(path, sizeof path, "/r/p/releases/download/v1.2.3/%s", asset);
                if (i == 0)
                    add_route(&routes, path, 2, 200, NULL, big, (int)grown.pay_n[0] + 8);
                else
                    add_route(&routes, path, 2, 200, NULL, grown.pay[i], (int)grown.pay_n[i]);
            }
            pf_mock_set_release(mock, &routes);
        }
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_SIZE);
        CHECK(rejected_is(dir, grown.sha));
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        one_case_dir(root, "trunc", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 200, 1, 1, 1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_TRUNC);
        CHECK(rejected_absent(dir));
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        one_case_dir(root, "nf", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 404, 0, 0, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_NOTFOUND);
        CHECK(rejected_absent(dir));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 1 && st.hit_rel == 1 && st.hit_rel_body == 0);
    }

    {
        char dir[512], buildp[512];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        one_case_dir(root, "lim", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        arm_direct(mock, &rel, 429, 0, 0, -1, 0);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_LIMIT);
        CHECK(rejected_absent(dir));
    }

    {
        char dir[512], buildp[512], loc[384];
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        pf_mock_release routes;
        int port = pf_mock_https_port(mock);
        int rc;
        one_case_dir(root, "evil", dir, sizeof dir);
        snprintf(buildp, sizeof buildp, "%s/build", dir);
        write_build(buildp, 1);
        rel_clear(&routes);
        snprintf(loc, sizeof loc, "https://evil.test.local:%d/b/man?sig=SECRETQUERYTOKEN", port);
        add_route(&routes, "/r/p/releases/latest/download/update-manifest.txt", 1, 302, loc, NULL, 0);
        pf_mock_set_release(mock, &routes);
        pf_mock_reset_stats(mock);
        fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
        g_fetch_log_n = 0;
        g_fetch_log[0] = 0;
        pf_log_set(on_fetch_log, NULL);
        rc = pf_upd_fetch(&fc, &fr);
        pf_log_set(NULL, NULL);
        CHECK(rc == PF_UPF_REDIRECT);
        CHECK(strstr(g_fetch_log, "update fetch REDIRECT") != NULL);
        CHECK(strstr(g_fetch_log, "http=REDIRECT") != NULL);
        CHECK(strstr(g_fetch_log, "status=302") != NULL);
        CHECK(strstr(g_fetch_log, "SECRETQUERYTOKEN") == NULL);
        CHECK(strstr(g_fetch_log, "sig=") == NULL);
        CHECK(strstr(g_fetch_log, "?") == NULL);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 1);
        CHECK(st.hit_rel_body == 0);
        CHECK(rejected_absent(dir));
    }

    /* Downgrade and an equal build do not ask for payloads. */
    {
        unsigned run;
        for (run = 8; run >= 7; run--) {
            char dir[512], buildp[512], tag[32];
            pf_upd_fetch_cfg fc;
            pf_upd_fetch_result fr;
            pf_mock_stats st;
            snprintf(tag, sizeof tag, "old%u", run);
            one_case_dir(root, tag, dir, sizeof dir);
            snprintf(buildp, sizeof buildp, "%s/build", dir);
            write_build(buildp, run);
            arm_direct(mock, &rel, 200, 1, 1, -1, 0);
            pf_mock_reset_stats(mock);
            fill_fetch(&fc, mock, resolv, dir, floor, pub, buildp);
            CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_OLD);
            CHECK(rejected_absent(dir));
            pf_mock_copy_stats(mock, &st);
            CHECK(st.hit_rel_body == 2);
            if (run == 7) break;
        }
    }

    /* A manifest that names a newer key set fetches the object before payloads.
       A manifest at the current number does not. issued_at is not the clock. */
    {
        mbedtls_pk_context kb, kc, kd;
        struct release ksrel;
        char bC[400], bD[400], text[2048], twopem[512], fl[512], dir[512], buildp[512], path[512];
        unsigned char ksig[128];
        size_t kn = 0, ksig_n = 0;
        int k;
        pf_upd_keyset *image = NULL;
        pf_upd_fetch_cfg fc;
        pf_upd_fetch_result fr;
        pf_mock_stats st;
        mbedtls_pk_init(&kb);
        mbedtls_pk_init(&kc);
        mbedtls_pk_init(&kd);
        if (make_p256(&kb) != 0 || make_p256(&kc) != 0 || make_p256(&kd) != 0 ||
            spki_b64(&kc, bC, sizeof bC) != 0 || spki_b64(&kd, bD, sizeof bD) != 0) {
            CHECK(0);
        } else {
            unsigned char p0[512], p1[512];
            char buf[1200];
            size_t n0, n1;
            CHECK(mbedtls_pk_write_pubkey_pem(&sk, p0, sizeof p0) == 0);
            CHECK(mbedtls_pk_write_pubkey_pem(&kb, p1, sizeof p1) == 0);
            n0 = strlen((char *)p0);
            n1 = strlen((char *)p1);
            memcpy(buf, p0, n0);
            memcpy(buf + n0, p1, n1);
            snprintf(twopem, sizeof twopem, "%s/two.pem", root);
            CHECK(write_file(twopem, buf, n0 + n1) == 0);
            k = snprintf(text, sizeof text, "pf1007-keyset-v1\nkeyset=2\nkey1=%s\nkey2=%s\n", bC, bD);
            CHECK(k > 0 && (size_t)k < sizeof text);
            kn = (size_t)k;
            CHECK(sign_ks(&kb, text, kn, ksig, &ksig_n) == 0);
            CHECK(build_release_ks(&ksrel, &kc, 7, 2) == 0);
            one_case_dir(root, "ksrot", dir, sizeof dir);
            snprintf(buildp, sizeof buildp, "%s/build", dir);
            snprintf(fl, sizeof fl, "%s/floor", dir);
            write_build(buildp, 1);
            CHECK(ensure_dir(fl) == 0);
            arm_keyset(mock, &ksrel, (const unsigned char *)text, (int)kn, ksig, (int)ksig_n);
            pf_mock_reset_stats(mock);
            fill_fetch(&fc, mock, resolv, dir, fl, twopem, buildp);
            CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_OK);
            snprintf(path, sizeof path, "%s/staged/update-keyset.txt", dir);
            CHECK(access(path, F_OK) == 0);
            snprintf(path, sizeof path, "%s/staged/update-keyset.sig", dir);
            CHECK(access(path, F_OK) == 0);

            CHECK(pf_upd_keyset_load(twopem, &image) == PF_UPD_OK);
            one_case_dir(root, "kssame", dir, sizeof dir);
            snprintf(buildp, sizeof buildp, "%s/build", dir);
            snprintf(fl, sizeof fl, "%s/floor", dir);
            write_build(buildp, 1);
            CHECK(ensure_dir(fl) == 0);
            CHECK(pf_upd_keyset_store(twopem, fl, image, text, kn, ksig, ksig_n) == PF_UPD_OK);
            pf_upd_keyset_free(image);
            image = NULL;
            arm_keyset(mock, &ksrel, NULL, 0, NULL, 0);
            pf_mock_reset_stats(mock);
            fill_fetch(&fc, mock, resolv, dir, fl, twopem, buildp);
            CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_OK);
            snprintf(path, sizeof path, "%s/staged/update-keyset.txt", dir);
            CHECK(access(path, F_OK) != 0);

            one_case_dir(root, "kscorrupt", dir, sizeof dir);
            snprintf(buildp, sizeof buildp, "%s/build", dir);
            snprintf(fl, sizeof fl, "%s/floor", dir);
            write_build(buildp, 1);
            CHECK(ensure_dir(fl) == 0);
            snprintf(path, sizeof path, "%s/keyset", fl);
            CHECK(write_file(path, "garbage\n", 8) == 0);
            arm_direct(mock, &rel, 200, 1, 1, -1, 0);
            pf_mock_reset_stats(mock);
            fill_fetch(&fc, mock, resolv, dir, fl, twopem, buildp);
            CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_NOKEY);
            pf_mock_copy_stats(mock, &st);
            CHECK(st.hit_rel_body == 0);

            one_case_dir(root, "stale", dir, sizeof dir);
            snprintf(buildp, sizeof buildp, "%s/build", dir);
            snprintf(fl, sizeof fl, "%s/floor", dir);
            write_build(buildp, 1);
            CHECK(ensure_dir(fl) == 0);
            snprintf(path, sizeof path, "%s/update.issued_at", fl);
            CHECK(write_file(path, "2000000000\n", 11) == 0);
            arm_direct(mock, &rel, 200, 1, 1, -1, 0);
            pf_mock_reset_stats(mock);
            fill_fetch(&fc, mock, resolv, dir, fl, pub, buildp);
            CHECK(pf_upd_fetch(&fc, &fr) == PF_UPF_STALE);
            pf_mock_copy_stats(mock, &st);
            CHECK(st.hit_rel_body == 2);
        }
        pf_upd_keyset_free(image);
        mbedtls_pk_free(&kb);
        mbedtls_pk_free(&kc);
        mbedtls_pk_free(&kd);
    }

    /* Service thread. */
    {
        char cfgdir[512], cmd_none[512], cmd_slot[512], up[512], fl[512];
        pf_upd_settings set;
        pf_update_svc_cfg sc;
        snprintf(cfgdir, sizeof cfgdir, "%s/cfg", root);
        snprintf(cmd_none, sizeof cmd_none, "%s/cmd-none", root);
        snprintf(cmd_slot, sizeof cmd_slot, "%s/cmd-slot", root);
        CHECK(ensure_dir(cfgdir) == 0);
        CHECK(write_file(cmd_none, "console=ttyS0\n", 14) == 0);
        CHECK(write_file(cmd_slot, "pf_slot=a\n", 10) == 0);
        pf_config_set_dir(cfgdir);
        CHECK(pf_update_settings_get(&set) == 0);
        CHECK(set.check_on == 1 && set.tap_only == 0);
        pf_update_test_wait_hook(on_wait);

        memset(&gw, 0, sizeof gw);
        gw.mode = W_UNSUP;
        memset(&sc, 0, sizeof sc);
        sc.cmdline_path = cmd_none;
        sc.update_dir = floor;
        sc.floor_dir = floor;
        sc.pubkey_path = pub;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.st0 == PF_UPD_ST_UNSUPPORTED);
        CHECK(gw.ms0 == 1000);

        set.check_on = 0;
        set.tap_only = 0;
        CHECK(pf_update_settings_set(&set) == 0);
        memset(&gw, 0, sizeof gw);
        gw.mode = W_DIS;
        sc.cmdline_path = cmd_slot;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.st0 == PF_UPD_ST_DISABLED);

        /* Staged and ready, tap-only: offer, never the install callback. */
        snprintf(up, sizeof up, "%s/tap", root);
        snprintf(fl, sizeof fl, "%s/tapfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        CHECK(ensure_dir(up) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        set.check_on = 1;
        set.tap_only = 1;
        CHECK(pf_update_settings_set(&set) == 0);
        memset(&gw, 0, sizeof gw);
        gw.mode = W_TAP;
        memset(&sc, 0, sizeof sc);
        sc.cmdline_path = cmd_slot;
        sc.update_dir = up;
        sc.floor_dir = fl;
        sc.pubkey_path = pub;
        sc.install_reboot = on_reboot;
        sc.install_ctx = &gw.installs;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.st0 == PF_UPD_ST_READY);
        CHECK(gw.installs == 0);
        {
            char path[512];
            snprintf(path, sizeof path, "%s/staged/INSTALL", up);
            CHECK(access(path, F_OK) != 0);
        }

        /* In the 02:00 window the callback runs once. */
        snprintf(up, sizeof up, "%s/inst", root);
        snprintf(fl, sizeof fl, "%s/instfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        set.check_on = 1;
        set.tap_only = 0;
        CHECK(pf_update_settings_set(&set) == 0);
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        sc.install_reboot = on_reboot;
        sc.install_ctx = &gw.installs;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 1);
        CHECK(gw.st0 == PF_UPD_ST_INSTALLING);
        {
            char path[512];
            snprintf(path, sizeof path, "%s/staged/INSTALL", up);
            CHECK(access(path, F_OK) == 0);
        }

        /* A touch inside the idle gap offers the bundle and does not install. */
        snprintf(up, sizeof up, "%s/touch1", root);
        snprintf(fl, sizeof fl, "%s/touch1floor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        pf_update_test_input_age(60000);
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        sc.install_reboot = on_reboot;
        sc.install_ctx = &gw.installs;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 0);
        CHECK(gw.st0 == PF_UPD_ST_READY);

        snprintf(up, sizeof up, "%s/touch11", root);
        snprintf(fl, sizeof fl, "%s/touch11floor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        pf_update_test_input_age(11 * 60 * 1000);
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 1);
        CHECK(gw.st0 == PF_UPD_ST_INSTALLING);
        pf_update_test_input_age(PF_UPD_TOUCH_IDLE_MS);

        /* America/Phoenix is UTC-7 with no DST. 09:30 UTC is 02:30 there. */
        {
            char zonep[512];
            snprintf(zonep, sizeof zonep, "%s/time.txt", cfgdir);
            CHECK(write_file(zonep, "zone=America/Phoenix\n", 21) == 0);
            g_now = (time_t)(((long long)PF_SOURCE_DATE_EPOCH / 86400 + 2) * 86400 + 9 * 3600 + 1800);
        }
        snprintf(up, sizeof up, "%s/phx-in", root);
        snprintf(fl, sizeof fl, "%s/phx-in-floor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 1);
        CHECK(gw.st0 == PF_UPD_ST_INSTALLING);

        g_now = (time_t)(((long long)PF_SOURCE_DATE_EPOCH / 86400 + 2) * 86400 + 2 * 3600 + 1800);
        snprintf(up, sizeof up, "%s/phx-out", root);
        snprintf(fl, sizeof fl, "%s/phx-out-floor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 0);
        CHECK(gw.st0 == PF_UPD_ST_READY);
        {
            char zonep[512];
            snprintf(zonep, sizeof zonep, "%s/time.txt", cfgdir);
            CHECK(unlink(zonep) == 0);
        }

        /* Missing zone token uses America/Phoenix. 09:30 UTC is 02:30 there. */
        g_now = (time_t)(((long long)PF_SOURCE_DATE_EPOCH / 86400 + 2) * 86400 + 9 * 3600 + 1800);
        snprintf(up, sizeof up, "%s/phx-default", root);
        snprintf(fl, sizeof fl, "%s/phx-default-floor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char staged[512], path[512];
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/update-manifest.txt", staged);
            CHECK(write_file(path, rel.man, rel.man_n) == 0);
        }
        memset(&gw, 0, sizeof gw);
        gw.mode = W_INST;
        sc.update_dir = up;
        sc.floor_dir = fl;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.installs == 1);
        CHECK(gw.st0 == PF_UPD_ST_INSTALLING);

        snprintf(up, sizeof up, "%s/roll", root);
        snprintf(fl, sizeof fl, "%s/rollfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char path[512];
            snprintf(path, sizeof path, "%s/rollback_notice", fl);
            CHECK(write_file(path, "1\n", 2) == 0);
        }
        memset(&gw, 0, sizeof gw);
        gw.mode = W_ROLL;
        sc.update_dir = up;
        sc.floor_dir = fl;
        sc.install_reboot = on_reboot;
        sc.install_ctx = &gw.installs;
        pf_update_test_history_clear();
        pf_update_service_start_cfg(cfgdir, &sc);
        CHECK(wait_svc() == 1);
        CHECK(gw.st0 == PF_UPD_ST_ROLLED_BACK);
        CHECK(gw.st1 == PF_UPD_ST_UPTODATE);

        /* check-now skips the first-check timer. A 404 becomes FAILED. */
        snprintf(up, sizeof up, "%s/now", root);
        snprintf(fl, sizeof fl, "%s/nowfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char buildp[512];
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            arm_direct(mock, &rel, 404, 0, 0, -1, 0);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_NOW;
            memset(&sc, 0, sizeof sc);
            sc.cmdline_path = cmd_slot;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.pubkey_path = pub;
            sc.build_file = buildp;
            sc.host = "qc.test.local";
            sc.port = pf_mock_https_port(mock);
            sc.allow_hosts = k_hosts;
            sc.repo = "r/p";
            sc.resolv_path = resolv;
            sc.connect_ms = 5000;
            sc.read_ms = 5000;
            sc.manifest_total_ms = 15000;
            sc.payload_total_ms = 20000;
            sc.install_reboot = on_reboot;
            sc.install_ctx = &gw.installs;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.ms0 == 600000);
            CHECK(gw.ms1 == 900000);
            CHECK(gw.st1 == PF_UPD_ST_FAILED);
            CHECK(gw.err == PF_UPF_NOTFOUND);
            CHECK(hist_has(PF_UPD_ST_CHECKING));
            CHECK(gw.installs == 0);
        }

        snprintf(up, sizeof up, "%s/svcgood", root);
        snprintf(fl, sizeof fl, "%s/svcgoodfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char buildp[512];
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            arm_good(mock, &rel);
            set.tap_only = 1;
            set.check_on = 1;
            CHECK(pf_update_settings_set(&set) == 0);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_GOOD;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.build_file = buildp;
            sc.install_ctx = &gw.installs;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.ms0 == 600000);
            CHECK(gw.ms1 == 86400000);
            CHECK(gw.st1 == PF_UPD_ST_READY);
            CHECK(gw.installs == 0);
            CHECK(hist_seq(PF_UPD_ST_CHECKING, PF_UPD_ST_DOWNLOADING, PF_UPD_ST_READY));
        }

        /* Off keeps last_check, and a staged update or a rollback still shows. */
        set.check_on = 0;
        set.tap_only = 0;
        CHECK(pf_update_settings_set(&set) == 0);
        snprintf(up, sizeof up, "%s/offkeep", root);
        snprintf(fl, sizeof fl, "%s/offkeepfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char path[512], buildp[512];
            const char *lc = "1700000000\n0\n";
            snprintf(path, sizeof path, "%s/last_check", up);
            CHECK(write_file(path, lc, strlen(lc)) == 0);
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_OFFKEEP;
            memset(&sc, 0, sizeof sc);
            sc.cmdline_path = cmd_slot;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.build_file = buildp;
            sc.pubkey_path = pub;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.st0 == PF_UPD_ST_DISABLED);
            CHECK(gw.lc0 == 1700000000);
        }
        snprintf(up, sizeof up, "%s/offready", root);
        snprintf(fl, sizeof fl, "%s/offreadyfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char path[512], staged[512], buildp[512];
            const char *lc = "1700000000\n0\n";
            snprintf(staged, sizeof staged, "%s/staged", up);
            CHECK(ensure_dir(staged) == 0);
            snprintf(path, sizeof path, "%s/READY", staged);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/last_check", up);
            CHECK(write_file(path, lc, strlen(lc)) == 0);
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_OFFKEEP;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.build_file = buildp;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.st0 == PF_UPD_ST_READY);
            CHECK(gw.lc0 == 1700000000);
        }
        snprintf(up, sizeof up, "%s/offroll", root);
        snprintf(fl, sizeof fl, "%s/offrollfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char path[512], buildp[512];
            const char *lc = "1700000000\n0\n";
            snprintf(path, sizeof path, "%s/rollback_notice", fl);
            CHECK(write_file(path, "1\n", 2) == 0);
            snprintf(path, sizeof path, "%s/last_check", up);
            CHECK(write_file(path, lc, strlen(lc)) == 0);
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_OFFKEEP;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.build_file = buildp;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.st0 == PF_UPD_ST_ROLLED_BACK);
            CHECK(gw.lc0 == 1700000000);
        }

        /* A manual check while Off still runs. The first publish stays DISABLED. */
        snprintf(up, sizeof up, "%s/offnow", root);
        snprintf(fl, sizeof fl, "%s/offnowfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char buildp[512];
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            arm_direct(mock, &rel, 404, 0, 0, -1, 0);
            memset(&gw, 0, sizeof gw);
            gw.mode = W_OFFNOW;
            memset(&sc, 0, sizeof sc);
            sc.cmdline_path = cmd_slot;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.pubkey_path = pub;
            sc.build_file = buildp;
            sc.host = "qc.test.local";
            sc.port = pf_mock_https_port(mock);
            sc.allow_hosts = k_hosts;
            sc.repo = "r/p";
            sc.resolv_path = resolv;
            sc.connect_ms = 5000;
            sc.read_ms = 5000;
            sc.manifest_total_ms = 15000;
            sc.payload_total_ms = 20000;
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_svc() == 1);
            CHECK(gw.ms0 == 1000);
            CHECK(gw.st0 == PF_UPD_ST_DISABLED);
            CHECK(gw.st1 == PF_UPD_ST_FAILED);
            CHECK(gw.err == PF_UPF_NOTFOUND);
            CHECK(hist_has(PF_UPD_ST_CHECKING));
        }

        /* Real sleep: the wait hook must not hide sleep_ms ignoring
           g_check_now. A request during the first-check wait and during
           reschedule() must start a check well under the 90 s UI deadline. */
        set.check_on = 1;
        set.tap_only = 0;
        CHECK(pf_update_settings_set(&set) == 0);
        snprintf(up, sizeof up, "%s/wakereal", root);
        snprintf(fl, sizeof fl, "%s/wakerealfloor", root);
        CHECK(ensure_dir(up) == 0 && ensure_dir(fl) == 0);
        {
            char buildp[512];
            snprintf(buildp, sizeof buildp, "%s/build", up);
            write_build(buildp, 1);
            arm_direct(mock, &rel, 404, 0, 0, -1, 0);
            memset(&sc, 0, sizeof sc);
            sc.cmdline_path = cmd_slot;
            sc.update_dir = up;
            sc.floor_dir = fl;
            sc.pubkey_path = pub;
            sc.build_file = buildp;
            sc.host = "qc.test.local";
            sc.port = pf_mock_https_port(mock);
            sc.allow_hosts = k_hosts;
            sc.repo = "r/p";
            sc.resolv_path = resolv;
            sc.connect_ms = 5000;
            sc.read_ms = 5000;
            sc.manifest_total_ms = 15000;
            sc.payload_total_ms = 20000;
            pf_update_test_wait_hook(NULL);
            pf_update_test_history_clear();
            pf_update_service_start_cfg(cfgdir, &sc);
            CHECK(wait_state(PF_UPD_ST_UPTODATE, 3000) == 1);
            usleep(300000);
            CHECK(hist_count(PF_UPD_ST_CHECKING) == 0);
            pf_update_check_now();
            CHECK(wait_hist_count(PF_UPD_ST_CHECKING, 1, 2000) == 1);
            CHECK(wait_state(PF_UPD_ST_FAILED, 5000) == 1);
            usleep(300000);
            pf_update_check_now();
            CHECK(wait_hist_count(PF_UPD_ST_CHECKING, 2, 2000) == 1);
            pf_update_test_cancel();
            pf_update_service_stop();
        }
        pf_update_test_wait_hook(NULL);
    }

out:
    pf_update_service_stop();
    if (mock) pf_mock_set_release(mock, NULL);
    if (mock) pf_mock_stop(mock);
    if (have1) mbedtls_pk_free(&sk);
    if (have2) mbedtls_pk_free(&sk2);
    pf_update_test_wait_hook(NULL);
    pf_update_test_idle_hook(NULL);
    pf_update_test_input_age(-1);
    pf_update_test_space_free(NULL);
    pf_update_test_jitter(NULL);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_net_test_paths(NULL, NULL);
    pf_clock_test_set_trusted(0);
    pf_clock_test_hooks(NULL, NULL);
    if (had_tz)
        setenv("TZ", saved_tz, 1);
    else
        unsetenv("TZ");
    tzset();
    pf_config_set_dir(saved_cfg);
}
