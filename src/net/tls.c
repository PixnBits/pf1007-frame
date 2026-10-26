#define _GNU_SOURCE
#include "tls.h"

#include "ca.h"
#include "clock.h"
#include "log.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <pthread.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

/* One slot per certificate in a verify pass. mbedtls's chain cap is
   MBEDTLS_X509_MAX_INTERMEDIATE_CA + 2. */
#define PF_TLS_RECORDED_MAX 10
_Static_assert(PF_TLS_RECORDED_MAX >= MBEDTLS_X509_MAX_VERIFY_CHAIN_SIZE,
               "recorded slots cover mbedtls's verify chain");

/* Last handshake on this thread. Cleared at the start of each handshake
   and again when that handshake verifies. A failed verify keeps the flags. */
static _Thread_local uint32_t g_vrfy_flags;
static _Thread_local int g_vrfy_set;
/* Leaf SHA-256 from the last verify on this thread, including a cert the
   trust store rejected. Display only. Cleared at each handshake start. */
static _Thread_local unsigned char g_leaf_sha[32];
static _Thread_local int g_leaf_set;

static void leaf_clear(void) {
    memset(g_leaf_sha, 0, sizeof g_leaf_sha);
    g_leaf_set = 0;
}

static void vrfy_note(uint32_t flags) {
    if (flags == 0) {
        g_vrfy_flags = 0;
        g_vrfy_set = 0;
        return;
    }
    g_vrfy_flags = flags;
    g_vrfy_set = 1;
}

struct pf_tls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    int fd;
    int (*cancel)(void);
    const int64_t *deadline_ms;
    int handshake_ok;
    unsigned char rec_sha[PF_TLS_RECORDED_MAX][32];
    time_t rec_nb[PF_TLS_RECORDED_MAX];
    int rec_depth[PF_TLS_RECORDED_MAX];
    unsigned char rec_in_ca[PF_TLS_RECORDED_MAX];
    int nrec;
    int rec_overflow;
    int vrfy_depth;
};

static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_drbg;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static int g_rng_ok;

static void tls_init_once(void) {
    const unsigned char pers[] = "pf1007-tls";
    psa_status_t ps;
    ps = psa_crypto_init();
    if (ps != PSA_SUCCESS && ps != PSA_ERROR_ALREADY_EXISTS) {
        pf_logf("tls psa init failed");
        return;
    }
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_drbg);
    if (mbedtls_ctr_drbg_seed(&g_drbg, mbedtls_entropy_func, &g_entropy,
                              pers, sizeof pers - 1) != 0) {
        pf_logf("tls drbg seed failed");
        return;
    }
    g_rng_ok = 1;
}

static int ensure_rng(void) {
    pthread_once(&g_once, tls_init_once);
    return g_rng_ok ? 0 : -1;
}

static int tls_verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags);

static int bio_wait(const pf_tls *t, short ev) {
    for (;;) {
        struct pollfd p;
        int64_t now, left;
        int slice, pr;
        if (t->cancel && t->cancel()) return -2;
        if (!t->deadline_ms) return -1;
        now = pf_mono_ms();
        left = *t->deadline_ms - now;
        if (left <= 0) return -2;
        slice = left > 200 ? 200 : (int)left;
        p.fd = t->fd;
        p.events = ev;
        pr = poll(&p, 1, slice);
        if (pr > 0) return 0;
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) return -1;
    }
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    pf_tls *t = (pf_tls *)ctx;
    int w;
    ssize_t n;
    w = bio_wait(t, POLLOUT);
    if (w == -2) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (w < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    n = send(t->fd, buf, len, MSG_NOSIGNAL);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (n <= 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return (int)n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    pf_tls *t = (pf_tls *)ctx;
    int w;
    ssize_t n;
    w = bio_wait(t, POLLIN);
    if (w == -2) return MBEDTLS_ERR_SSL_TIMEOUT;
    if (w < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    n = recv(t->fd, buf, len, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (n == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
    return (int)n;
}

int pf_tls_verify_flags_selfsigned(uint32_t flags) {
    return flags == MBEDTLS_X509_BADCERT_NOT_TRUSTED;
}

int pf_tls_verify_was_selfsigned(void) {
    if (!g_vrfy_set) return 0;
    return pf_tls_verify_flags_selfsigned(g_vrfy_flags);
}

int pf_tls_leaf_sha256(unsigned char out[32]) {
    if (!out || !g_leaf_set) return -1;
    memcpy(out, g_leaf_sha, 32);
    return 0;
}

/* Groups of 4 hex digits, single spaces. 32 bytes need 79 characters. */
int pf_tls_leaf_grouped(char *out, size_t n) {
    static const char hex[] = "0123456789ABCDEF";
    int i, o = 0;
    if (!out || n == 0) return -1;
    out[0] = 0;
    if (!g_leaf_set || n < 80) return -1;
    for (i = 0; i < 32; i++) {
        if (i && (i % 2) == 0) out[o++] = ' ';
        out[o++] = hex[g_leaf_sha[i] >> 4];
        out[o++] = hex[g_leaf_sha[i] & 15];
    }
    out[o] = 0;
    return 0;
}

int pf_tls_handshake(pf_tls **out, const pf_tls_opts *opt) {
    pf_tls *t;
    int rc, ret;
    uint32_t flags;
    vrfy_note(0);
    leaf_clear();
    if (out) *out = NULL;
    if (!out || !opt || opt->fd < 0 || !opt->hostname || !opt->hostname[0] ||
        !opt->ca_pem || opt->ca_pem_len < 16)
        return -1;
    if (!pf_clock_ready()) {
        pf_logf("tls clock gate closed");
        return -1;
    }
    pf_ca_install_time();
    if (ensure_rng() != 0) return -1;
    t = (pf_tls *)calloc(1, sizeof *t);
    if (!t) return -1;
    t->fd = opt->fd;
    t->cancel = opt->cancel;
    t->deadline_ms = opt->deadline_ms;
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_x509_crt_init(&t->ca);
    rc = mbedtls_x509_crt_parse(&t->ca, opt->ca_pem, opt->ca_pem_len);
    if (pf_ca_chain_ok(&t->ca, rc) != 0) {
        pf_logf("tls ca bundle rejected");
        pf_tls_free(t);
        return -1;
    }
    if (mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        pf_tls_free(t);
        return -1;
    }
    mbedtls_ssl_conf_min_tls_version(&t->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&t->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_cert_profile(&t->conf, pf_ca_profile());
    mbedtls_ssl_conf_ca_chain(&t->conf, &t->ca, NULL);
    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &g_drbg);
    t->nrec = 0;
    t->rec_overflow = 0;
    t->vrfy_depth = -1;
    mbedtls_ssl_conf_verify(&t->conf, tls_verify_cb, t);
    if (mbedtls_ssl_setup(&t->ssl, &t->conf) != 0) {
        pf_tls_free(t);
        return -1;
    }
    if (mbedtls_ssl_set_hostname(&t->ssl, opt->hostname) != 0) {
        pf_logf("tls sni rejected");
        pf_tls_free(t);
        return -1;
    }
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_recv, NULL);
    while ((ret = mbedtls_ssl_handshake(&t->ssl)) != 0) {
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        flags = mbedtls_ssl_get_verify_result(&t->ssl);
        if (flags != 0) vrfy_note(flags);
        if (ret == MBEDTLS_ERR_SSL_TIMEOUT) {
            pf_logf("tls handshake timeout");
            pf_tls_free(t);
            return -2;
        }
        pf_logf("tls handshake failed");
        pf_tls_free(t);
        return -1;
    }
    flags = mbedtls_ssl_get_verify_result(&t->ssl);
    if (flags != 0) {
        vrfy_note(flags);
        pf_logf("tls verify failed flags %u", (unsigned)flags);
        pf_tls_free(t);
        return -1;
    }
    vrfy_note(0);
    t->handshake_ok = 1;
    *out = t;
    return 0;
}

/* Howard Hinnant civil_from_days inverse: days since 1970-01-01. */
static int civil_days(int year, unsigned m, unsigned d, int64_t *out) {
    int64_t y, era, yoe, doy, doe, month;
    if (m < 1 || m > 12 || d < 1 || d > 31) return -1;
    y = year;
    month = (int64_t)m;
    y -= (month <= 2);
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + (int64_t)d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    *out = era * 146097 + doe - 719468;
    return 0;
}

static int x509_unix(const mbedtls_x509_time *tm, time_t *out) {
    int64_t days, sec;
    if (!tm || !out) return -1;
    if (tm->year < 1970 || tm->mon < 1 || tm->mon > 12) return -1;
    if (tm->day < 1 || tm->day > 31 || tm->hour < 0 || tm->hour > 23) return -1;
    if (tm->min < 0 || tm->min > 59 || tm->sec < 0 || tm->sec > 60) return -1;
    if (civil_days(tm->year, (unsigned)tm->mon, (unsigned)tm->day, &days) != 0) return -1;
    sec = days * 86400 + (int64_t)tm->hour * 3600 + (int64_t)tm->min * 60 + (int64_t)tm->sec;
    if (sec < 0) return -1;
    *out = (time_t)sec;
    if ((int64_t)*out != sec) return -1;
    return 0;
}

/* True when crt is one of the configured CA certificates. */
static int crt_in_ca(const mbedtls_x509_crt *ca, const mbedtls_x509_crt *crt) {
    const mbedtls_x509_crt *c;
    if (!ca || !crt || !crt->raw.p || crt->raw.len == 0) return 0;
    for (c = ca; c != NULL; c = c->next) {
        if (!c->raw.p || c->raw.len != crt->raw.len) continue;
        if (memcmp(c->raw.p, crt->raw.p, crt->raw.len) == 0) return 1;
    }
    return 0;
}

/* One verify pass per handshake. mbedtls calls this once per certificate
   in the chain it built, from the trust anchor at the top depth down to
   the leaf. The record resets at each handshake (vrfy_depth is set to -1
   before the handshake) and again when a pass's depth does not decrease.
   *flags is left unchanged. */
static int tls_verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags) {
    pf_tls *t = (pf_tls *)ctx;
    unsigned char dig[32];
    time_t nb = 0;
    int fresh;
    (void)flags;
    if (!t || !crt || depth < 0) return 0;
    if (depth == 0 && crt->raw.p && crt->raw.len > 0 &&
        mbedtls_sha256(crt->raw.p, crt->raw.len, dig, 0) == 0) {
        memcpy(g_leaf_sha, dig, 32);
        g_leaf_set = 1;
    }
    fresh = (t->vrfy_depth < 0 || depth >= t->vrfy_depth);
    if (fresh) {
        t->nrec = 0;
        t->rec_overflow = 0;
        memset(t->rec_sha, 0, sizeof t->rec_sha);
        memset(t->rec_nb, 0, sizeof t->rec_nb);
        memset(t->rec_depth, 0, sizeof t->rec_depth);
        memset(t->rec_in_ca, 0, sizeof t->rec_in_ca);
    }
    t->vrfy_depth = depth;
    if (t->rec_overflow) return 0;
    if (t->nrec >= PF_TLS_RECORDED_MAX || !crt->raw.p || crt->raw.len == 0 ||
        mbedtls_sha256(crt->raw.p, crt->raw.len, dig, 0) != 0 ||
        x509_unix(&crt->valid_from, &nb) != 0) {
        t->rec_overflow = 1;
        return 0;
    }
    memcpy(t->rec_sha[t->nrec], dig, 32);
    t->rec_nb[t->nrec] = nb;
    t->rec_depth[t->nrec] = depth;
    t->rec_in_ca[t->nrec] = crt_in_ca(&t->ca, crt) ? 1 : 0;
    t->nrec++;
    return 0;
}

/* Indexes of recorded certificates that are not the top depth and not in
   the CA chain. The top depth is the trust anchor slot. */
static int recorded_used(const pf_tls *t, int *idx, int cap) {
    int max_d, i, n;
    uint32_t flags;
    if (!t || !t->handshake_ok || t->rec_overflow || t->nrec < 1 || !idx || cap < 1) return -1;
    flags = mbedtls_ssl_get_verify_result(&t->ssl);
    if (flags != 0) return -1;
    max_d = t->rec_depth[0];
    for (i = 1; i < t->nrec; i++) {
        if (t->rec_depth[i] > max_d) max_d = t->rec_depth[i];
    }
    n = 0;
    for (i = 0; i < t->nrec; i++) {
        if (t->rec_depth[i] == max_d) continue;
        if (t->rec_in_ca[i]) continue;
        if (n >= cap) return -1;
        idx[n++] = i;
    }
    if (n < 1) return -1;
    return n;
}

int pf_tls_chain_not_before(const pf_tls *t, time_t *out) {
    int idx[PF_TLS_RECORDED_MAX];
    int n, i;
    time_t latest;
    if (!t || !out) return -1;
    n = recorded_used(t, idx, PF_TLS_RECORDED_MAX);
    if (n < 1) return -1;
    latest = t->rec_nb[idx[0]];
    for (i = 1; i < n; i++) {
        if (t->rec_nb[idx[i]] > latest) latest = t->rec_nb[idx[i]];
    }
    *out = latest;
    return 0;
}

int pf_tls_recorded_sha256(const pf_tls *t, unsigned char digs[][32], int cap) {
    int idx[PF_TLS_RECORDED_MAX];
    int n, i;
    if (!t || !digs || cap < 1) return -1;
    n = recorded_used(t, idx, PF_TLS_RECORDED_MAX);
    if (n < 1 || cap < n) return -1;
    for (i = 0; i < n; i++) memcpy(digs[i], t->rec_sha[idx[i]], 32);
    return n;
}

int pf_tls_read(pf_tls *t, void *buf, size_t n, size_t *got) {
    int r;
    if (got) *got = 0;
    if (!t || !buf || !got || n == 0) return -1;
    if (n > 16384) n = 16384;
    for (;;) {
        r = mbedtls_ssl_read(&t->ssl, (unsigned char *)buf, n);
        if (r > 0) {
            *got = (size_t)r;
            return 0;
        }
        if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) return -2;
        return -1;
    }
}

int pf_tls_write(pf_tls *t, const void *buf, size_t n) {
    const unsigned char *p = (const unsigned char *)buf;
    size_t off = 0;
    if (!t || (!buf && n)) return -1;
    while (off < n) {
        int r = mbedtls_ssl_write(&t->ssl, p + off, n - off);
        if (r > 0) {
            off += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) return -2;
        return -1;
    }
    return 0;
}

void pf_tls_free(pf_tls *t) {
    if (!t) return;
    if (t->handshake_ok) mbedtls_ssl_close_notify(&t->ssl);
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->ca);
    free(t);
}
