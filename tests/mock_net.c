#define _GNU_SOURCE
/* Test harness only. listen() and bind() here are the mock server.
   Production code must not do this. The socket grep skips tests/. */
#include "mock_net.h"
#include "tmp_sweep.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include "src/net/ca.h"

struct pf_mock {
    pf_mock_opt opt;
    pthread_mutex_t mu;
    pthread_t dns_th;
    pthread_t https_th;
    volatile int stop;
    int dns_started;
    int https_started;
    int dns_udp;
    int dns_tcp;
    int sntp_udp;
    int https_fd;
    volatile int https_hold;
    int dns_port;
    int sntp_port;
    int https_port;
    int tids[8];
    int n_tids;
    pf_mock_stats stats;
    pf_mock_release rel;
    /* Heap copies of route bodies. An in-flight request holds pointers
       from an earlier rel snapshot, so these live until the HTTPS
       thread has been joined. */
    unsigned char **owned;
    int owned_n;
    int owned_cap;
    int list_101_left;
    int cert_which;
    char dir[512];
    char ca_path[640];
    char wrong_ca[640];
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt crt[3];
    mbedtls_pk_context key[3];
    mbedtls_ssl_config conf[3];
    int ssl_ready;
};

/* Listen fds are closed from pf_mock_stop while the server threads poll them. */
static int mock_stopping(const pf_mock *m) {
    return __atomic_load_n(&m->stop, __ATOMIC_ACQUIRE);
}

static void mock_request_stop(pf_mock *m) {
    __atomic_store_n(&m->stop, 1, __ATOMIC_RELEASE);
}

static int fd_load(int *fd) {
    return __atomic_load_n(fd, __ATOMIC_ACQUIRE);
}

static void fd_store(int *fd, int v) {
    __atomic_store_n(fd, v, __ATOMIC_RELEASE);
}

static void fd_close(int *fd) {
    int cur = __atomic_exchange_n(fd, -1, __ATOMIC_ACQ_REL);
    if (cur >= 0) close(cur);
}

static int hold_on(const pf_mock *m) {
    return __atomic_load_n(&m->https_hold, __ATOMIC_ACQUIRE);
}

static void note_tid(pf_mock *m) {
    int t = (int)syscall(SYS_gettid);
    pthread_mutex_lock(&m->mu);
    if (m->n_tids < 8) m->tids[m->n_tids++] = t;
    pthread_mutex_unlock(&m->mu);
}

static int set_nb(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int bind_udp(int port, int *out_port) {
    int fd, on = 1;
    struct sockaddr_in in;
    socklen_t sl = sizeof in;
    fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    in.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&in, sizeof in) != 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    if (getsockname(fd, (struct sockaddr *)&in, &sl) != 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    set_nb(fd);
    if (out_port) *out_port = ntohs(in.sin_port);
    return fd;
}

static int bind_tcp(int port) {
    int fd, on = 1;
    struct sockaddr_in in;
    socklen_t sl = sizeof in;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    in.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&in, sizeof in) != 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    if (listen(fd, 16) != 0) {
        int err = errno;
        close(fd);
        errno = err;
        return -1;
    }
    set_nb(fd);
    if (port == 0) {
        if (getsockname(fd, (struct sockaddr *)&in, &sl) != 0) {
            int err = errno;
            close(fd);
            errno = err;
            return -1;
        }
    }
    return fd;
}

/* EADDRINUSE on the TCP listen (the UDP port can already be a live TCP
   port) retries with a new ephemeral port. Other errors fail immediately. */
int pf_mock_bind_dns_pair(int prefer_port, int *udp_fd, int *tcp_fd, int *out_port) {
    int attempt;
    int port;
    if (!udp_fd || !tcp_fd || !out_port) return -1;
    if (prefer_port < 0 || prefer_port > 65535) return -1;
    *udp_fd = -1;
    *tcp_fd = -1;
    *out_port = 0;
    port = prefer_port;
    for (attempt = 0; attempt < 8; attempt++) {
        int udp, tcp, got = 0, err;
        udp = bind_udp(port, &got);
        if (udp < 0) {
            err = errno;
            if (err != EADDRINUSE) {
                fprintf(stderr, "pf_mock_start: dns bind: %s\n", strerror(err));
                return -1;
            }
            port = 0;
            continue;
        }
        tcp = bind_tcp(got);
        if (tcp >= 0) {
            *udp_fd = udp;
            *tcp_fd = tcp;
            *out_port = got;
            return 0;
        }
        err = errno;
        close(udp);
        if (err != EADDRINUSE) {
            fprintf(stderr, "pf_mock_start: dns bind: %s\n", strerror(err));
            return -1;
        }
        port = 0;
    }
    fprintf(stderr, "pf_mock_start: dns bind: %s\n", strerror(EADDRINUSE));
    return -1;
}

static int put_name(uint8_t *dst, int cap, const char *name) {
    int n = 0;
    const char *p = name;
    if (!name || !name[0]) return -1;
    while (*p) {
        const char *dot = strchr(p, '.');
        int lab = dot ? (int)(dot - p) : (int)strlen(p);
        if (lab <= 0 || lab > 63 || n + lab + 2 > cap) return -1;
        dst[n++] = (uint8_t)lab;
        memcpy(dst + n, p, (size_t)lab);
        n += lab;
        if (!dot) break;
        p = dot + 1;
    }
    if (n + 1 > cap) return -1;
    dst[n++] = 0;
    return n;
}

static int read_name(const uint8_t *pkt, int len, int off, char *out, int out_n, int *used) {
    int i = 0, pos = off, guard = 0;
    if (used) *used = 0;
    while (pos < len && guard++ < 32) {
        int lab = pkt[pos];
        if (lab == 0) {
            if (i == 0) out[0] = 0;
            else out[i - 1] = 0;
            if (used) *used = pos + 1 - off;
            return 0;
        }
        if ((lab & 0xC0) == 0xC0) return -1;
        pos++;
        if (lab > 63 || pos + lab > len || i + lab + 1 >= out_n) return -1;
        memcpy(out + i, pkt + pos, (size_t)lab);
        i += lab;
        out[i++] = '.';
        pos += lab;
    }
    return -1;
}

static void wr16(uint8_t *p, unsigned v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void wr32(uint8_t *p, unsigned v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int dns_answer(const uint8_t *q, int qlen, uint8_t *out, int cap, int *tcp_used) {
    char name[256];
    int used = 0, qtype, nlen, an = 0;
    unsigned id;
    if (qlen < 12 || cap < 512) return -1;
    if (read_name(q, qlen, 12, name, sizeof name, &used) != 0) return -1;
    if (12 + used + 4 > qlen) return -1;
    qtype = (q[12 + used] << 8) | q[13 + used];
    id = (unsigned)((q[0] << 8) | q[1]);
    if (strcmp(name, "drop.test") == 0) return 0;
    if (strcmp(name, "badid.test") == 0) id ^= 0xffffu;
    if (strcmp(name, "tc.test") == 0 && !tcp_used) {
        memset(out, 0, 12);
        wr16(out, (unsigned short)id);
        wr16(out + 2, 0x8380);
        return 12;
    }
    if (tcp_used && strcmp(name, "tc.test") == 0) *tcp_used = 1;
    memset(out, 0, 12);
    wr16(out, (unsigned short)id);
    wr16(out + 2, 0x8180);
    wr16(out + 4, 1);
    if (12 + used + 4 > cap) return -1;
    memcpy(out + 12, q + 12, (size_t)used + 4);
    nlen = 12 + used + 4;
    if (qtype == 28) {
        wr16(out + 6, 0);
        return nlen;
    }
    if (qtype != 1) {
        wr16(out + 6, 0);
        return nlen;
    }
    if (strncmp(name, "c", 1) == 0 && strstr(name, ".test") && name[1] >= '0' && name[1] <= '9') {
        int depth = atoi(name + 1);
        char target[64];
        int tn;
        if (depth > 0) {
            snprintf(target, sizeof target, "c%d.test", depth - 1);
            if (nlen + 12 + 64 > cap) return -1;
            wr16(out + nlen, 0xC00C);
            wr16(out + nlen + 2, 5);
            wr16(out + nlen + 4, 1);
            wr32(out + nlen + 6, 99999);
            tn = put_name(out + nlen + 12, cap - (nlen + 12), target);
            if (tn < 0) return -1;
            wr16(out + nlen + 10, (unsigned)tn);
            an = 1;
            nlen += 12 + tn;
            wr16(out + 6, (unsigned)an);
            return nlen;
        }
    }
    if (strcmp(name, "alias.example.com") == 0 || strcmp(name, "jump.local") == 0) {
        const char *target = (name[0] == 'a') ? "hidden.local" : "outside.example.com";
        int tn;
        if (nlen + 12 + 64 > cap) return -1;
        wr16(out + nlen, 0xC00C);
        wr16(out + nlen + 2, 5);
        wr16(out + nlen + 4, 1);
        wr32(out + nlen + 6, 60);
        tn = put_name(out + nlen + 12, cap - (nlen + 12), target);
        if (tn < 0) return -1;
        wr16(out + nlen + 10, (unsigned)tn);
        wr16(out + 6, 1);
        return nlen + 12 + tn;
    }
    /* No address. A public-looking name still gets the default below, and the
       client drops loopback for those. nx.test.local is a fast miss. */
    if (strcmp(name, "nx.test.local") == 0) {
        wr16(out + 6, 0);
        return nlen;
    }
    /* Release-server names. Explicit so a later default cannot drop them.
       gh and evil are refused before a dial; they still resolve here. */
    if (strcmp(name, "assets.test.local") == 0 || strcmp(name, "objects.test.local") == 0 ||
        strcmp(name, "gh.test.local") == 0 || strcmp(name, "evil.test.local") == 0) {
        if (nlen + 16 > cap) return -1;
        wr16(out + nlen, 0xC00C);
        wr16(out + nlen + 2, 1);
        wr16(out + nlen + 4, 1);
        wr32(out + nlen + 6, 99999);
        wr16(out + nlen + 10, 4);
        out[nlen + 12] = 127;
        out[nlen + 13] = 0;
        out[nlen + 14] = 0;
        out[nlen + 15] = 1;
        wr16(out + 6, 1);
        return nlen + 16;
    }
    if (strcmp(name, "hidden.local") == 0 || strcmp(name, "outside.example.com") == 0) {
        if (nlen + 16 > cap) return -1;
        wr16(out + nlen, 0xC00C);
        wr16(out + nlen + 2, 1);
        wr16(out + nlen + 4, 1);
        wr32(out + nlen + 6, 60);
        wr16(out + nlen + 10, 4);
        out[nlen + 12] = 10;
        out[nlen + 13] = 9;
        out[nlen + 14] = 8;
        out[nlen + 15] = 7;
        wr16(out + 6, 1);
        return nlen + 16;
    }
    if (nlen + 16 > cap) return -1;
    wr16(out + nlen, 0xC00C);
    wr16(out + nlen + 2, 1);
    wr16(out + nlen + 4, 1);
    wr32(out + nlen + 6, 99999);
    wr16(out + nlen + 10, 4);
    out[nlen + 12] = 127;
    out[nlen + 13] = 0;
    out[nlen + 14] = 0;
    out[nlen + 15] = 1;
    wr16(out + 6, 1);
    return nlen + 16;
}

static void dns_udp_once(pf_mock *m) {
    uint8_t q[512], a[512];
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    int n, alen, fd;
    fd = fd_load(&m->dns_udp);
    if (fd < 0) return;
    n = (int)recvfrom(fd, q, sizeof q, 0, (struct sockaddr *)&ss, &sl);
    if (n < 12) return;
    alen = dns_answer(q, n, a, sizeof a, NULL);
    if (alen > 0) sendto(fd, a, (size_t)alen, MSG_NOSIGNAL, (struct sockaddr *)&ss, sl);
}

static void dns_tcp_once(pf_mock *m, int fd) {
    uint8_t hdr[2], q[512], a[512];
    int n = 0, alen, flag = 0;
    while (n < 2) {
        struct pollfd p;
        int r;
        p.fd = fd;
        p.events = POLLIN;
        if (poll(&p, 1, 500) <= 0) return;
        r = (int)recv(fd, hdr + n, (size_t)(2 - n), 0);
        if (r <= 0) return;
        n += r;
    }
    n = (hdr[0] << 8) | hdr[1];
    if (n < 12 || n > (int)sizeof q) return;
    {
        int got = 0;
        while (got < n) {
            int r = (int)recv(fd, q + got, (size_t)(n - got), 0);
            if (r <= 0) return;
            got += r;
        }
    }
    alen = dns_answer(q, n, a, sizeof a, &flag);
    if (flag) {
        pthread_mutex_lock(&m->mu);
        m->stats.dns_tcp++;
        pthread_mutex_unlock(&m->mu);
    }
    if (alen <= 0) return;
    hdr[0] = (uint8_t)(alen >> 8);
    hdr[1] = (uint8_t)alen;
    if (send(fd, hdr, 2, MSG_NOSIGNAL) != 2) return;
    send(fd, a, (size_t)alen, MSG_NOSIGNAL);
}

static void sntp_once(pf_mock *m) {
    uint8_t q[48], r[48];
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    pf_mock_opt opt;
    int n, fd;
    uint32_t sec;
    fd = fd_load(&m->sntp_udp);
    if (fd < 0) return;
    n = (int)recvfrom(fd, q, sizeof q, 0, (struct sockaddr *)&ss, &sl);
    if (n < 48) return;
    pthread_mutex_lock(&m->mu);
    opt = m->opt;
    m->stats.sntp_queries++;
    pthread_mutex_unlock(&m->mu);
    memset(r, 0, sizeof r);
    r[0] = (uint8_t)(((opt.sntp_li & 3) << 6) | 0x20 | (opt.sntp_mode & 7));
    r[1] = (uint8_t)opt.sntp_stratum;
    if (!opt.sntp_bad_origin) memcpy(r + 24, q + 40, 8);
    if (!opt.sntp_zero_tx) {
        time_t unix_s = opt.sntp_unix ? opt.sntp_unix : (time_t)1893456000;
        sec = (uint32_t)unix_s + 2208988800u;
        wr32(r + 40, sec);
        r[47] = 1;
    }
    sendto(fd, r, sizeof r, MSG_NOSIGNAL, (struct sockaddr *)&ss, sl);
}

static void *dns_thread(void *arg) {
    pf_mock *m = (pf_mock *)arg;
    note_tid(m);
    while (!mock_stopping(m)) {
        struct pollfd p[3];
        int pr, udp, tcp, sntp;
        udp = fd_load(&m->dns_udp);
        tcp = fd_load(&m->dns_tcp);
        sntp = fd_load(&m->sntp_udp);
        if (udp < 0 || tcp < 0 || sntp < 0) break;
        p[0].fd = udp;
        p[0].events = POLLIN;
        p[1].fd = tcp;
        p[1].events = POLLIN;
        p[2].fd = sntp;
        p[2].events = POLLIN;
        pr = poll(p, 3, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (p[0].revents & POLLIN) dns_udp_once(m);
        if (p[2].revents & POLLIN) sntp_once(m);
        if (p[1].revents & POLLIN) {
            struct sockaddr_in in;
            socklen_t sl = sizeof in;
            int fd = accept(tcp, (struct sockaddr *)&in, &sl);
            if (fd >= 0) {
                dns_tcp_once(m, fd);
                close(fd);
            }
        }
    }
    return NULL;
}

typedef struct {
    pf_mock *m;
    int fd;
} bio_t;

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    bio_t *b = (bio_t *)ctx;
    struct pollfd p;
    ssize_t n;
    int pr;
    if (mock_stopping(b->m)) return MBEDTLS_ERR_SSL_TIMEOUT;
    p.fd = b->fd;
    p.events = POLLOUT;
    pr = poll(&p, 1, 200);
    if (pr == 0) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (pr < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    n = send(b->fd, buf, len, MSG_NOSIGNAL);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_WRITE;
    if (n <= 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    return (int)n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    bio_t *b = (bio_t *)ctx;
    struct pollfd p;
    ssize_t n;
    int pr;
    if (mock_stopping(b->m)) return MBEDTLS_ERR_SSL_TIMEOUT;
    p.fd = b->fd;
    p.events = POLLIN;
    pr = poll(&p, 1, 200);
    if (pr == 0) return MBEDTLS_ERR_SSL_WANT_READ;
    if (pr < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    n = recv(b->fd, buf, len, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (n == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
    return (int)n;
}

static int ssl_read_full(mbedtls_ssl_context *ssl, bio_t *b, void *buf, size_t n) {
    unsigned char *p = (unsigned char *)buf;
    size_t off = 0;
    (void)b;
    while (off < n) {
        int r = mbedtls_ssl_read(ssl, p + off, n - off);
        if (r > 0) {
            off += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        return -1;
    }
    return 0;
}

static int ssl_write_full(mbedtls_ssl_context *ssl, const void *buf, size_t n) {
    const unsigned char *p = (const unsigned char *)buf;
    size_t off = 0;
    while (off < n) {
        int r = mbedtls_ssl_write(ssl, p + off, n - off);
        if (r > 0) {
            off += (size_t)r;
            continue;
        }
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        return -1;
    }
    return 0;
}

static int hdr_value(const char *hdr, const char *name, char *out, size_t n) {
    size_t ln = strlen(name);
    const char *p = hdr;
    while (*p) {
        const char *eol = strstr(p, "\r\n");
        size_t line = eol ? (size_t)(eol - p) : strlen(p);
        if (line > ln && p[ln] == ':' && strncasecmp(p, name, ln) == 0) {
            const char *v = p + ln + 1;
            size_t vn;
            while (*v == ' ') v++;
            vn = (eol ? (size_t)(eol - v) : strlen(v));
            if (vn >= n) vn = n - 1;
            memcpy(out, v, vn);
            out[vn] = 0;
            return 0;
        }
        if (!eol) break;
        p = eol + 2;
    }
    return -1;
}

static void urldec(char *s) {
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hex[3] = {r[1], r[2], 0};
            *w++ = (char)strtol(hex, NULL, 16);
            r += 3;
        } else if (*r == '+') {
            *w++ = ' ';
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

static int form_copy(const char *body, const char *key, char *out, size_t n) {
    size_t klen = strlen(key);
    const char *p = body;
    if (!out || n == 0) return -1;
    out[0] = 0;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            char tmp[512];
            const char *v = p + klen + 1;
            const char *amp = strchr(v, '&');
            size_t vn = amp ? (size_t)(amp - v) : strlen(v);
            if (vn >= sizeof tmp) vn = sizeof tmp - 1;
            memcpy(tmp, v, vn);
            tmp[vn] = 0;
            urldec(tmp);
            snprintf(out, n, "%s", tmp);
            return 0;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return -1;
}

static int form_eq(const char *body, const char *key, const char *expect) {
    char tmp[512];
    if (form_copy(body, key, tmp, sizeof tmp) != 0) return 0;
    return strcmp(tmp, expect) == 0;
}

/* JSON string value of a key. "id" does not match inside "serverID". */
static int json_key_str(const char *body, const char *key, char *out, size_t n) {
    char pat[80];
    const char *p;
    size_t klen;
    if (!body || !key || !out || n == 0) return -1;
    out[0] = 0;
    snprintf(pat, sizeof pat, "\"%s\"", key);
    klen = strlen(pat);
    p = body;
    while ((p = strstr(p, pat)) != NULL) {
        const char *v = p + klen;
        while (*v == ' ' || *v == '\t') v++;
        if (*v != ':') {
            p += klen;
            continue;
        }
        v++;
        while (*v == ' ' || *v == '\t') v++;
        if (*v != '"') {
            p += klen;
            continue;
        }
        v++;
        {
            size_t i = 0;
            while (*v && *v != '"' && i + 1 < n) out[i++] = *v++;
            out[i] = 0;
            return *v == '"' ? 0 : -1;
        }
    }
    return -1;
}

static int reply(mbedtls_ssl_context *ssl, int status, const char *extra, const void *body, size_t n,
                 const char *ctype);

static int redir_abs(mbedtls_ssl_context *ssl, int status, const char *scheme, const char *host,
                     int port, const char *path) {
    char extra[384];
    int n = snprintf(extra, sizeof extra, "Location: %s://%s:%d%s\r\n", scheme, host, port, path);
    if (n < 0 || (size_t)n >= sizeof extra) return -1;
    return reply(ssl, status, extra, "", 0, "text/plain");
}

static void note_land(pf_mock *m, const char *method, const char *hdr, const char *body) {
    size_t n = body ? strlen(body) : 0;
    pthread_mutex_lock(&m->mu);
    m->stats.hit_land++;
    snprintf(m->stats.seen_land_method, sizeof m->stats.seen_land_method, "%s", method ? method : "");
    m->stats.seen_land_host[0] = 0;
    if (hdr) hdr_value(hdr, "Host", m->stats.seen_land_host, sizeof m->stats.seen_land_host);
    if (n < sizeof m->stats.seen_land_body) {
        if (n) memcpy(m->stats.seen_land_body, body, n);
        m->stats.seen_land_body[n] = 0;
        m->stats.seen_land_len = (int)n;
    } else {
        m->stats.seen_land_body[0] = 0;
        m->stats.seen_land_len = -1;
    }
    pthread_mutex_unlock(&m->mu);
}

static int entry_login_path(const char *path, int *marked) {
    *marked = 0;
    if (strncmp(path, "/webapi/entry.cgi", 17) != 0) return 0;
    if (path[17] == 0) return 1;
    if (path[17] != '?') return 0;
    *marked = strstr(path, "pf_hop=1") != NULL;
    return 1;
}

static time_t g_reply_date;

static void imf_date(time_t t, char *out, size_t n) {
    struct tm tm;
    static const char *wd[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *mo[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    out[0] = 0;
    if (!gmtime_r(&t, &tm) || tm.tm_wday < 0 || tm.tm_wday > 6 || tm.tm_mon < 0 || tm.tm_mon > 11)
        return;
    snprintf(out, n, "%s, %02d %s %04d %02d:%02d:%02d GMT", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon],
             tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

static int reply(mbedtls_ssl_context *ssl, int status, const char *extra, const void *body, size_t n, const char *ctype) {
    char hdr[1400];
    char dated[1200];
    const char *use = extra ? extra : "";
    if (g_reply_date > 0) {
        char d[64];
        imf_date(g_reply_date, d, sizeof d);
        if (d[0]) {
            int dn = snprintf(dated, sizeof dated, "Date: %s\r\n%s", d, use);
            if (dn > 0 && (size_t)dn < sizeof dated) use = dated;
        }
    }
    int h = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d x\r\nContent-Length: %zu\r\nConnection: keep-alive\r\n"
                     "Content-Type: %s\r\n%s\r\n",
                     status, n, ctype ? ctype : "application/octet-stream", use);
    if (h < 0 || (size_t)h >= sizeof hdr) return -1;
    if (ssl_write_full(ssl, hdr, (size_t)h) != 0) return -1;
    if (n && ssl_write_full(ssl, body, n) != 0) return -1;
    return 0;
}

static int wait_hangup(pf_mock *m, int fd, int ms) {
    int left = ms;
    while (left > 0) {
        struct pollfd p;
        int slice = left > 100 ? 100 : left;
        int pr;
        if (mock_stopping(m)) return -1;
        p.fd = fd;
        p.events = POLLIN | POLLHUP | POLLERR;
        pr = poll(&p, 1, slice);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr > 0) {
            char b;
            if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) return 0;
            if (p.revents & POLLIN) {
                int n = (int)recv(fd, &b, 1, MSG_PEEK | MSG_DONTWAIT);
                if (n == 0) return 0;
                if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
            }
        }
        left -= slice;
    }
    return -1;
}

static void nap_ms(pf_mock *m, int ms) {
    int left = ms;
    while (left > 0) {
        int slice = left > 200 ? 200 : left;
        if (mock_stopping(m)) return;
        poll(NULL, 0, slice);
        left -= slice;
    }
}

static int write_fill(mbedtls_ssl_context *ssl, unsigned char fill, int n) {
    unsigned char buf[512];
    if (n < 0) return -1;
    memset(buf, fill ? fill : 'B', sizeof buf);
    while (n > 0) {
        int chunk = n > (int)sizeof buf ? (int)sizeof buf : n;
        if (ssl_write_full(ssl, buf, (size_t)chunk) != 0) return -1;
        n -= chunk;
    }
    return 0;
}

static int write_span(mbedtls_ssl_context *ssl, const unsigned char *p, int n) {
    if (n < 0 || (n > 0 && !p)) return -1;
    while (n > 0) {
        int chunk = n > 512 ? 512 : n;
        if (ssl_write_full(ssl, p, (size_t)chunk) != 0) return -1;
        p += chunk;
        n -= chunk;
    }
    return 0;
}

static int stream_release_body(pf_mock *m, mbedtls_ssl_context *ssl, int fd, const pf_mock_rel_route *rt) {
    int total = rt->body_len < 0 ? 0 : rt->body_len;
    int slice = rt->slice > 0 ? rt->slice : 512;
    int sent = 0;
    int send_n = total;
    int status = rt->status > 0 ? rt->status : 200;
    char hdr[256];
    int h;
    if (slice > 4096) slice = 4096;
    if (rt->truncate_at >= 0 && rt->truncate_at < send_n) send_n = rt->truncate_at;
    if (rt->stall_after >= 0 && rt->stall_after < send_n) send_n = rt->stall_after;
    if (rt->chunked) {
        h = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d x\r\nTransfer-Encoding: chunked\r\nConnection: keep-alive\r\n"
                     "Content-Type: application/octet-stream\r\n\r\n",
                     status);
    } else {
        h = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d x\r\nContent-Length: %d\r\nConnection: keep-alive\r\n"
                     "Content-Type: application/octet-stream\r\n\r\n",
                     status, total);
    }
    if (h < 0 || (size_t)h >= sizeof hdr) return -1;
    if (ssl_write_full(ssl, hdr, (size_t)h) != 0) return -1;
    while (sent < send_n) {
        int n = send_n - sent;
        if (n > slice) n = slice;
        if (rt->chunked) {
            char ch[32];
            int cn = snprintf(ch, sizeof ch, "%x\r\n", n);
            if (cn < 0 || (size_t)cn >= sizeof ch || ssl_write_full(ssl, ch, (size_t)cn) != 0) return -1;
        }
        if (rt->body) {
            if (write_span(ssl, rt->body + sent, n) != 0) return -1;
        } else if (write_fill(ssl, rt->fill, n) != 0) return -1;
        if (rt->chunked && ssl_write_full(ssl, "\r\n", 2) != 0) return -1;
        sent += n;
        if (sent < send_n && rt->gap_ms > 0) nap_ms(m, rt->gap_ms);
    }
    if (rt->stall_after >= 0) {
        wait_hangup(m, fd, 5000);
        return -1;
    }
    if (rt->truncate_at >= 0 && rt->truncate_at < total) return -1;
    if (rt->chunked && ssl_write_full(ssl, "0\r\n\r\n", 5) != 0) return -1;
    return 0;
}

/* 1 handled, 0 no route, -1 the connection should drop. */
static int release_serve(pf_mock *m, mbedtls_ssl_context *ssl, int fd, const pf_mock_release *rel,
                         const char *path) {
    int i, n = rel->n_routes;
    if (n < 0) return 0;
    if (n > PF_MOCK_REL_ROUTES) n = PF_MOCK_REL_ROUTES;
    for (i = 0; i < n; i++) {
        const pf_mock_rel_route *rt = &rel->route[i];
        if (!rt->path[0] || strcmp(rt->path, path) != 0) continue;
        pthread_mutex_lock(&m->mu);
        m->stats.hit_rel++;
        if (rt->kind == 2) m->stats.hit_rel_body++;
        pthread_mutex_unlock(&m->mu);
        if (rt->kind == 1) {
            char extra[420];
            int status = rt->status > 0 ? rt->status : 302;
            int kn = snprintf(extra, sizeof extra, "Location: %s\r\n", rt->location);
            if (kn < 0 || (size_t)kn >= sizeof extra) return -1;
            return reply(ssl, status, extra, "", 0, "text/plain") == 0 ? 1 : -1;
        }
        if (rt->kind == 2) return stream_release_body(m, ssl, fd, rt) == 0 ? 1 : -1;
        if (rt->status == 404 || rt->status == 429)
            return reply(ssl, rt->status, NULL, "", 0, "text/plain") == 0 ? 1 : -1;
        return 0;
    }
    return 0;
}

static int write_repeat(mbedtls_ssl_context *ssl, char ch, size_t n) {
    char buf[256];
    memset(buf, ch, sizeof buf);
    while (n) {
        size_t c = n > sizeof buf ? sizeof buf : n;
        if (ssl_write_full(ssl, buf, c) != 0) return -1;
        n -= c;
    }
    return 0;
}

static int write_pad_line(mbedtls_ssl_context *ssl) {
    char line[89];
    memcpy(line, "X-Pad: ", 7);
    memset(line + 7, 'p', 80);
    line[87] = '\r';
    line[88] = '\n';
    return ssl_write_full(ssl, line, sizeof line);
}

/* Header block through the blank line is just under `target` and at least
   target-89. 12000 sits above the old 8192 cap and under 32 KiB. 33000
   sits above 32 KiB. */
static int send_header_block(mbedtls_ssl_context *ssl, size_t target) {
    const char *status = "HTTP/1.1 200 x\r\n";
    const char *tail = "Content-Length: 2\r\n\r\n";
    size_t sent = strlen(status);
    size_t tail_n = strlen(tail);
    if (ssl_write_full(ssl, status, sent) != 0) return -1;
    while (sent + sizeof(char[89]) + tail_n < target) {
        if (write_pad_line(ssl) != 0) return -1;
        sent += 89;
    }
    if (ssl_write_full(ssl, tail, tail_n) != 0) return -1;
    return ssl_write_full(ssl, "OK", 2);
}

/* Location value is `value_n` bytes and names /hdr-land. with_csp adds one
   4300-byte Content-Security-Policy line after Location, matching GitHub's
   order (the long unused line follows a header the client keeps). */
static int send_loc_value(mbedtls_ssl_context *ssl, size_t value_n, int with_csp) {
    const char *head = "Location: /hdr-land?sig=";
    const char *end = "\r\nContent-Length: 0\r\nConnection: keep-alive\r\n\r\n";
    size_t head_n = strlen(head);
    if (value_n < head_n) return -1;
    if (ssl_write_full(ssl, "HTTP/1.1 302 x\r\n", 16) != 0) return -1;
    if (ssl_write_full(ssl, head, head_n) != 0) return -1;
    if (write_repeat(ssl, 'q', value_n - head_n) != 0) return -1;
    if (with_csp) {
        const char *cname = "\r\nContent-Security-Policy: ";
        size_t cn = strlen(cname);
        /* 2 bytes of the CRLF are already in cname. The CSP line itself is 4300. */
        if (cn < 2 || 4300 < cn - 2) return -1;
        if (ssl_write_full(ssl, cname, cn) != 0) return -1;
        if (write_repeat(ssl, 'a', 4300 - (cn - 2)) != 0) return -1;
    }
    return ssl_write_full(ssl, end, strlen(end));
}

static int send_status_over(mbedtls_ssl_context *ssl) {
    const char *st = "HTTP/1.1 200 ";
    size_t st_n = strlen(st);
    if (st_n > 2048) return -1;
    if (ssl_write_full(ssl, st, st_n) != 0) return -1;
    if (write_repeat(ssl, 'x', 2048 - st_n) != 0) return -1;
    return ssl_write_full(ssl, "\r\nContent-Length: 2\r\n\r\nOK", 25);
}

static int send_huge_unused(mbedtls_ssl_context *ssl) {
    const char *pre = "HTTP/1.1 200 x\r\nX-Unused: ";
    if (ssl_write_full(ssl, pre, strlen(pre)) != 0) return -1;
    if (write_repeat(ssl, 'u', 40000) != 0) return -1;
    return ssl_write_full(ssl, "\r\nContent-Length: 2\r\n\r\nOK", 25);
}

static int send_cl_over(mbedtls_ssl_context *ssl) {
    const char *pre = "HTTP/1.1 200 x\r\nContent-Length: ";
    if (ssl_write_full(ssl, pre, strlen(pre)) != 0) return -1;
    if (write_repeat(ssl, '1', 5000) != 0) return -1;
    return ssl_write_full(ssl, "\r\n\r\nX", 5);
}

/* Long unused line and no CRLF. The connection then closes. */
static int send_nocrlf(mbedtls_ssl_context *ssl) {
    const char *pre = "HTTP/1.1 200 x\r\nX-Unused: ";
    if (ssl_write_full(ssl, pre, strlen(pre)) != 0) return -1;
    if (write_repeat(ssl, 'z', 5000) != 0) return -1;
    return -1;
}

static int handle_request(pf_mock *m, mbedtls_ssl_context *ssl, int fd, const char *method, const char *path, const char *hdr, const char *body) {
    pf_mock_opt opt;
    pf_mock_release rel;
    char cookie[160], sharing[80], expect_pw[300], expect_id[80];
    pthread_mutex_lock(&m->mu);
    opt = m->opt;
    rel = m->rel;
    g_reply_date = opt.http_date;
    pthread_mutex_unlock(&m->mu);
    if (rel.on && method && strcmp(method, "GET") == 0) {
        int hr = release_serve(m, ssl, fd, &rel, path);
        if (hr < 0) return -1;
        if (hr > 0) return 0;
    }
    if (strcmp(path, "/cl-junk") == 0) {
        const char *s = "HTTP/1.1 200 x\r\nContent-Length: 1abc\r\n\r\nZ";
        return ssl_write_full(ssl, s, strlen(s));
    }
    if (strcmp(path, "/cl-dup") == 0) {
        const char *s = "HTTP/1.1 200 x\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nOK";
        return ssl_write_full(ssl, s, strlen(s));
    }
    if (strcmp(path, "/cl-conflict") == 0) {
        const char *s = "HTTP/1.1 200 x\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nAB";
        return ssl_write_full(ssl, s, strlen(s));
    }
    if (strcmp(path, "/cont-100") == 0) {
        const char *s = "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 x\r\nContent-Length: 2\r\n\r\nOK";
        return ssl_write_full(ssl, s, strlen(s));
    }
    if (strcmp(path, "/cont-body") == 0) {
        const char *s = "HTTP/1.1 100 Continue\r\nContent-Length: 1\r\n\r\nX";
        return ssl_write_full(ssl, s, strlen(s));
    }
    if (strcmp(path, "/redir-space") == 0)
        return reply(ssl, 302, "Location: /a b\r\n", "", 0, "text/plain");
    if (strcmp(path, "/redir-cross") == 0) {
        pthread_mutex_lock(&m->mu);
        m->stats.hit_cross++;
        pthread_mutex_unlock(&m->mu);
        return reply(ssl, 302, "Location: https://evil.example/x\r\n", "", 0, "text/plain");
    }
    if (strcmp(path, "/redir-ok") == 0)
        return reply(ssl, 302, "Location: /redir-done\r\n", "", 0, "text/plain");
    if (strcmp(path, "/redir-done") == 0) {
        pthread_mutex_lock(&m->mu);
        m->stats.hit_done++;
        pthread_mutex_unlock(&m->mu);
        return reply(ssl, 200, NULL, "landed", 6, "text/plain");
    }
    if (strcmp(path, "/redir-post") == 0) {
        pthread_mutex_lock(&m->mu);
        m->stats.hit_post++;
        pthread_mutex_unlock(&m->mu);
        return reply(ssl, 302, "Location: /redir-done\r\n", "", 0, "text/plain");
    }
    if (strcmp(path, "/redir-omit-port") == 0) {
        pthread_mutex_lock(&m->mu);
        m->stats.hit_omit++;
        pthread_mutex_unlock(&m->mu);
        return reply(ssl, 302, "Location: https://qc.test.local/redir-done\r\n", "", 0, "text/plain");
    }
    if (strcmp(path, "/post-land") == 0) {
        note_land(m, method, hdr, body);
        return reply(ssl, 200, NULL, "landed", 6, "text/plain");
    }
    if (strcmp(path, "/post-forbid") == 0) {
        pthread_mutex_lock(&m->mu);
        m->stats.hit_forbid++;
        pthread_mutex_unlock(&m->mu);
        return reply(ssl, 200, NULL, "no", 2, "text/plain");
    }
    /* relay.test.local resolves and is on the cert. *.quickconnect.to does not:
       the client drops a loopback answer for a public name. */
    if (strcmp(path, "/post-307") == 0)
        return redir_abs(ssl, 307, "https", "relay.test.local", m->https_port, "/post-land");
    /* Case and one trailing dot of the open host, then a quickconnect.to move. */
    if (strcmp(path, "/post-qc-case") == 0)
        return redir_abs(ssl, 307, "https", "Global.QuickConnect.To.", m->https_port,
                         "/post-qc-move");
    if (strcmp(path, "/post-qc-case-direct") == 0)
        return redir_abs(ssl, 307, "https", "Global.QuickConnect.To.", m->https_port,
                         "/post-direct");
    if (strcmp(path, "/post-qc-move") == 0)
        return redir_abs(ssl, 307, "https", "share1.box.quickconnect.to", m->https_port,
                         "/post-land");
    if (strcmp(path, "/post-qc-two") == 0)
        return redir_abs(ssl, 307, "https", "share1.box.quickconnect.to", m->https_port,
                         "/post-qc-two-b");
    if (strcmp(path, "/post-qc-two-b") == 0)
        return redir_abs(ssl, 307, "https", "share1.box2.quickconnect.to", m->https_port,
                         "/post-forbid");
    if (strcmp(path, "/post-308") == 0)
        return redir_abs(ssl, 308, "https", "relay.test.local", m->https_port, "/post-land");
    if (strcmp(path, "/post-307-http") == 0)
        return redir_abs(ssl, 307, "http", "relay.test.local", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-307-off") == 0)
        return redir_abs(ssl, 307, "https", "relay.test.local", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-307-evil") == 0)
        return redir_abs(ssl, 307, "https", "evilquickconnect.to", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-307-dot") == 0)
        return redir_abs(ssl, 307, "https", "quickconnect.to.evil.example", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-direct") == 0)
        return redir_abs(ssl, 307, "https", "share1.direct.quickconnect.to", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-other") == 0)
        return redir_abs(ssl, 307, "https", "other.box.quickconnect.to", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-back") == 0)
        return redir_abs(ssl, 307, "https", "qc.test.local", m->https_port, "/post-forbid");
    if (strcmp(path, "/post-nx") == 0)
        return redir_abs(ssl, 307, "https", "nx.test.local", m->https_port, "/post-forbid");
    /* Resolves like any other *.test.local name. Not a certificate SAN. */
    if (strcmp(path, "/post-nocert") == 0)
        return redir_abs(ssl, 307, "https", "nocert.test.local", m->https_port, "/post-land");
    if (strcmp(path, "/post-same") == 0) {
        char host[256], *colon;
        if (hdr_value(hdr, "Host", host, sizeof host) != 0 || !host[0])
            return reply(ssl, 400, NULL, "", 0, "text/plain");
        colon = strrchr(host, ':');
        if (colon && colon != host) {
            const char *hp = colon + 1;
            int dig = *hp != 0;
            for (; *hp; hp++)
                if (*hp < '0' || *hp > '9') dig = 0;
            if (dig) *colon = 0;
        }
        return redir_abs(ssl, 307, "https", host, m->https_port, "/post-land");
    }
    if (strcmp(path, "/post-z0443") == 0)
        return reply(ssl, 307, "Location: https://relay.test.local:0443/x\r\n", "", 0, "text/plain");
    if (strcmp(path, "/post-z00443") == 0)
        return reply(ssl, 307, "Location: https://relay.test.local:00443/x\r\n", "", 0, "text/plain");
    if (strcmp(path, "/post-z0") == 0)
        return reply(ssl, 307, "Location: https://relay.test.local:0/x\r\n", "", 0, "text/plain");
    if (strcmp(path, "/post-two-loc") == 0) {
        char extra[512];
        int nloc = snprintf(extra, sizeof extra,
                            "Location: https://relay.test.local:%d/post-land\r\n"
                            "Location: https://relay.test.local:%d/post-forbid\r\n",
                            m->https_port, m->https_port);
        if (nloc < 0 || (size_t)nloc >= sizeof extra) return -1;
        return reply(ssl, 307, extra, "", 0, "text/plain");
    }
    if (strcmp(path, "/post-100-loc") == 0) {
        char raw[640];
        int nraw = snprintf(raw, sizeof raw,
                            "HTTP/1.1 100 Continue\r\n"
                            "Location: https://relay.test.local:%d/post-forbid\r\n"
                            "\r\n"
                            "HTTP/1.1 307 x\r\n"
                            "Content-Length: 0\r\n"
                            "Location: https://relay.test.local:%d/post-land\r\n"
                            "\r\n",
                            m->https_port, m->https_port);
        if (nraw < 0 || (size_t)nraw >= sizeof raw) return -1;
        return ssl_write_full(ssl, raw, (size_t)nraw);
    }
    if (strcmp(path, "/hdr-nul") == 0) {
        static const unsigned char s[] =
            "HTTP/1.1 200 x\r\nX-Name: a\0b\r\nContent-Length: 2\r\n\r\nOK";
        return ssl_write_full(ssl, s, sizeof s - 1);
    }
    if (strcmp(path, "/hdr-csp") == 0) return send_loc_value(ssl, 930, 1);
    if (strcmp(path, "/hdr-loc-1500") == 0) return send_loc_value(ssl, 1500, 0);
    if (strcmp(path, "/hdr-loc-over") == 0) return send_loc_value(ssl, 5000, 0);
    if (strcmp(path, "/hdr-status-over") == 0) return send_status_over(ssl);
    if (strcmp(path, "/hdr-block-fit") == 0) return send_header_block(ssl, 12000);
    if (strcmp(path, "/hdr-block-over") == 0) return send_header_block(ssl, 33000);
    if (strcmp(path, "/hdr-line-over") == 0) return send_huge_unused(ssl);
    if (strcmp(path, "/hdr-cl-over") == 0) return send_cl_over(ssl);
    if (strcmp(path, "/hdr-nocrlf") == 0) return send_nocrlf(ssl);
    if (strncmp(path, "/hdr-land", 9) == 0 && (path[9] == 0 || path[9] == '?'))
        return reply(ssl, 200, NULL, "landed", 6, "text/plain");
    if (strcmp(path, "/post-302") == 0)
        return reply(ssl, 302, "Location: /post-forbid\r\n", "", 0, "text/plain");
    if (strcmp(path, "/post-303") == 0)
        return reply(ssl, 303, "Location: /post-forbid\r\n", "", 0, "text/plain");
    if (strcmp(path, "/get-cross") == 0)
        return redir_abs(ssl, 307, "https", "relay.test.local", m->https_port, "/post-forbid");
    if (strncmp(path, "/r3/", 4) == 0 && path[4] >= '0' && path[4] <= '9') {
        int idx = atoi(path + 4);
        char extra[64];
        pthread_mutex_lock(&m->mu);
        m->stats.hit_r3++;
        if (idx >= 3) m->stats.hit_r3_last++;
        pthread_mutex_unlock(&m->mu);
        if (idx < 3) {
            snprintf(extra, sizeof extra, "Location: /r3/%d\r\n", idx + 1);
            return reply(ssl, 307, extra, "", 0, "text/plain");
        }
        return reply(ssl, 200, NULL, "ok", 2, "text/plain");
    }
    if (strncmp(path, "/r2/", 4) == 0 && path[4] >= '0' && path[4] <= '9') {
        int idx = atoi(path + 4);
        char extra[64];
        if (idx < 2) {
            pthread_mutex_lock(&m->mu);
            m->stats.hit_r2++;
            pthread_mutex_unlock(&m->mu);
            snprintf(extra, sizeof extra, "Location: /r2/%d\r\n", idx + 1);
            return reply(ssl, 307, extra, "", 0, "text/plain");
        }
        pthread_mutex_lock(&m->mu);
        m->stats.hit_r2_last++;
        pthread_mutex_unlock(&m->mu);
        note_land(m, method, hdr, body);
        return reply(ssl, 200, NULL, "ok", 2, "text/plain");
    }
    if (strcmp(method, "POST") == 0 && strcmp(path, "/Serv.php") == 0) {
        char js[160];
        const char *missing =
            "{\"errno\":4,\"command\":\"get_server_info\",\"errinfo\":\"Service not found.\"}";
        char got_id[80], got_server[80];
        got_id[0] = 0;
        got_server[0] = 0;
        if (body) {
            json_key_str(body, "serverID", got_server, sizeof got_server);
            json_key_str(body, "id", got_id, sizeof got_id);
        }
        pthread_mutex_lock(&m->mu);
        if (got_server[0]) snprintf(m->stats.seen_server_id, sizeof m->stats.seen_server_id, "%s", got_server);
        if (got_id[0]) snprintf(m->stats.seen_server_qc, sizeof m->stats.seen_server_qc, "%s", got_id);
        pthread_mutex_unlock(&m->mu);
        if (strcmp(got_id, "mainapp_https") != 0)
            return reply(ssl, 200, NULL, missing, strlen(missing), "application/json");
        snprintf(js, sizeof js,
                 "{\"errno\":%d,\"command\":\"get_server_info\",\"server\":{\"relay_region\":\"box\"}}",
                 opt.serv_errno);
        return reply(ssl, 200, NULL, js, strlen(js), "application/json");
    }
    cookie[0] = 0;
    sharing[0] = 0;
    hdr_value(hdr, "Cookie", cookie, sizeof cookie);
    hdr_value(hdr, "X-SYNO-SHARING", sharing, sizeof sharing);
    if (sharing[0]) {
        pthread_mutex_lock(&m->mu);
        snprintf(m->stats.seen_hdr_sharing, sizeof m->stats.seen_hdr_sharing, "%s", sharing);
        pthread_mutex_unlock(&m->mu);
    }
    {
        int marked = 0;
        if (strcmp(method, "POST") == 0 && body && strstr(body, "method=login") &&
            entry_login_path(path, &marked)) {
        int ok_pw, ok_id;
        char sidhdr[256];
        char got_share[80];
        const char *bad = "{\"success\":false,\"error\":{\"code\":1001}}";
        const char *ok = "{\"success\":true}";
        /* Same host. relay.test.local is not under quickconnect.to. */
        if (!marked && !opt.login_redirect_off) {
            char host[256], extra[512], *colon;
            int nloc;
            if (hdr_value(hdr, "Host", host, sizeof host) != 0 || !host[0])
                return reply(ssl, 400, NULL, "", 0, "text/plain");
            colon = strrchr(host, ':');
            if (colon && colon != host) {
                const char *p = colon + 1;
                int dig = *p != 0;
                for (; *p; p++)
                    if (*p < '0' || *p > '9') dig = 0;
                if (dig) *colon = 0;
            }
            nloc = snprintf(extra, sizeof extra,
                            "Location: https://%s:%d/webapi/entry.cgi?pf_hop=1\r\n",
                            host, m->https_port);
            if (nloc < 0 || (size_t)nloc >= sizeof extra)
                return reply(ssl, 500, NULL, "", 0, "text/plain");
            pthread_mutex_lock(&m->mu);
            m->stats.login_redirects++;
            pthread_mutex_unlock(&m->mu);
            return reply(ssl, 307, extra, "", 0, "text/plain");
        }
        got_share[0] = 0;
        snprintf(expect_pw, sizeof expect_pw, "\"%s\"", opt.password ? opt.password : "");
        snprintf(expect_id, sizeof expect_id, "\"%s\"", opt.sharing_id ? opt.sharing_id : "");
        ok_pw = form_eq(body, "password", expect_pw);
        ok_id = form_eq(body, "sharing_id", expect_id);
        form_copy(body, "sharing_id", got_share, sizeof got_share);
        pthread_mutex_lock(&m->mu);
        m->stats.logins++;
        if (ok_pw && ok_id) m->stats.password_ok++;
        if (got_share[0]) snprintf(m->stats.seen_login_sharing, sizeof m->stats.seen_login_sharing, "%s", got_share);
        pthread_mutex_unlock(&m->mu);
        if (!ok_pw || opt.login_code == 1001)
            return reply(ssl, 200, NULL, bad, strlen(bad), "application/json");
        if (!ok_id || opt.login_code != 0) {
            char denied[96];
            int code = opt.login_code;
            int dn;
            if (!ok_id && code == 0) code = 404;
            dn = snprintf(denied, sizeof denied,
                          "{\"success\":false,\"error\":{\"code\":%d}}", code);
            if (dn < 0 || (size_t)dn >= sizeof denied) dn = 0;
            return reply(ssl, 200, NULL, denied, (size_t)dn, "application/json");
        }
        snprintf(sidhdr, sizeof sidhdr, "Set-Cookie: sharing_sid=%s; Path=/; HttpOnly\r\n", opt.sid ? opt.sid : "");
        return reply(ssl, 200, sidhdr, ok, strlen(ok), "application/json");
        }
    }
    if (strcmp(method, "POST") == 0 && body && strstr(body, "method=list")) {
        int offset = 0, emitted = 0, produced = 0, id, left;
        char *json;
        size_t used;
        const char *off;
        if (!opt.sharing_id || strcmp(sharing, opt.sharing_id) != 0 || !opt.sid || !strstr(cookie, opt.sid))
            return reply(ssl, 400, NULL, "no", 2, "text/plain");
        off = strstr(body, "offset=");
        if (off) offset = atoi(off + 7);
        pthread_mutex_lock(&m->mu);
        if (m->stats.n_offsets < 8) m->stats.offsets[m->stats.n_offsets++] = offset;
        m->stats.lists++;
        left = m->list_101_left;
        if (left > 0) m->list_101_left--;
        pthread_mutex_unlock(&m->mu);
        if (left > 0) {
            const char *e = "{\"success\":false,\"error\":{\"code\":101}}";
            return reply(ssl, 200, NULL, e, strlen(e), "application/json");
        }
        if (opt.fail_list_offset >= 0 && offset >= opt.fail_list_offset)
            return reply(ssl, 500, NULL, "", 0, "text/plain");
        json = (char *)malloc(256 * 1024);
        if (!json) return -1;
        used = (size_t)snprintf(json, 256 * 1024, "{\"success\":true,\"data\":{\"list\":[");
        for (id = 1; id <= opt.n_items && emitted < 100; id++) {
            int gen = (opt.changed_id == id) ? opt.cache_gen : 0;
            const char *type = (opt.video_last && id == opt.n_items) ? "video" : "photo";
            const char *fname = (opt.png_name_id && id == opt.png_name_id) ? ",\"filename\":\"pic.png\"" : "";
            int piece;
            if (opt.omit_id && id == opt.omit_id) continue;
            if (produced++ < offset) continue;
            piece = snprintf(json + used, 256 * 1024 - used,
                             "%s{\"id\":%d,\"type\":\"%s\"%s,\"additional\":{\"thumbnail\":{\"cache_key\":\"ck-%d-g%d\"}}}",
                             emitted ? "," : "", id, type, fname, id, gen);
            if (piece < 0 || used + (size_t)piece >= 256 * 1024) break;
            used += (size_t)piece;
            emitted++;
        }
        snprintf(json + used, 256 * 1024 - used, "]}}");
        used = strlen(json);
        {
            int rc = reply(ssl, 200, NULL, json, used, "application/json");
            free(json);
            return rc;
        }
    }
    if (strcmp(method, "GET") == 0 && strncmp(path, "/webapi/entry.cgi", 17) == 0) {
        int id = 0;
        const char *idp = strstr(path, "id=");
        const unsigned char *bytes;
        size_t blen;
        const char *ctype;
        if (!opt.sharing_id || strcmp(sharing, opt.sharing_id) != 0 || !opt.sid || !strstr(cookie, opt.sid))
            return reply(ssl, 400, NULL, "no", 2, "text/plain");
        if (!strstr(path, "_sharing_id=")) return reply(ssl, 400, NULL, "no", 2, "text/plain");
        {
            const char *q = strstr(path, "_sharing_id=");
            char tmp[80];
            size_t qi = 0;
            const char *v = q + 12;
            while (*v && *v != '&' && qi + 1 < sizeof tmp) tmp[qi++] = *v++;
            tmp[qi] = 0;
            urldec(tmp);
            pthread_mutex_lock(&m->mu);
            snprintf(m->stats.seen_query_sharing, sizeof m->stats.seen_query_sharing, "%s", tmp);
            pthread_mutex_unlock(&m->mu);
        }
        if (idp) id = atoi(idp + 3);
        pthread_mutex_lock(&m->mu);
        m->stats.thumbs++;
        if (id > 0 && id < 512) m->stats.thumb_count[id]++;
        pthread_mutex_unlock(&m->mu);
        if (opt.png_all || (opt.png_id && id == opt.png_id)) {
            bytes = opt.png;
            blen = opt.png_len;
            ctype = "image/png";
        } else if (opt.png_name_id && id == opt.png_name_id) {
            /* JPEG rendition of a PNG original. The type does not decide. */
            bytes = opt.jpeg;
            blen = opt.jpeg_len;
            ctype = "image/png";
        } else {
            bytes = opt.jpeg;
            blen = opt.jpeg_len;
            ctype = "image/jpeg";
        }
        if (!bytes || !blen) return reply(ssl, 404, NULL, "", 0, "text/plain");
        return reply(ssl, 200, NULL, bytes, blen, ctype);
    }
    return reply(ssl, 404, NULL, "", 0, "text/plain");
}

/* Follow targets in the header tests are longer than the old 800-byte cap. */
enum { MOCK_REQ_PATH_MAX = 4096 };

static int read_http(mbedtls_ssl_context *ssl, char **hdr_out, char **body_out, char *method,
                     size_t method_n, char *path, size_t path_n) {
    char *hdr = (char *)malloc(8192);
    size_t n = 0;
    char *end;
    long clen = 0;
    *hdr_out = NULL;
    *body_out = NULL;
    if (!hdr) return -1;
    while (n + 1 < 8192) {
        unsigned char ch;
        int r = mbedtls_ssl_read(ssl, &ch, 1);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0) {
            free(hdr);
            return -1;
        }
        hdr[n++] = (char)ch;
        hdr[n] = 0;
        if (n >= 4 && memcmp(hdr + n - 4, "\r\n\r\n", 4) == 0) break;
    }
    if (n < 4 || memcmp(hdr + n - 4, "\r\n\r\n", 4) != 0) {
        free(hdr);
        return -1;
    }
    {
        char *sp1 = strchr(hdr, ' ');
        char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
        if (!sp1 || !sp2) {
            free(hdr);
            return -1;
        }
        {
            size_t mlen = (size_t)(sp1 - hdr);
            size_t plen = (size_t)(sp2 - (sp1 + 1));
            if (mlen + 1 > method_n || plen + 1 > path_n) {
                free(hdr);
                return -1;
            }
            memcpy(method, hdr, mlen);
            method[mlen] = 0;
            memcpy(path, sp1 + 1, plen);
            path[plen] = 0;
        }
        {
            char *q = strchr(path, '?');
            /* Keep the query; handlers look at it. Strip nothing. */
            (void)q;
        }
    }
    end = strcasestr(hdr, "Content-Length:");
    if (end) clen = strtol(end + 15, NULL, 10);
    if (clen < 0 || clen > 65536) {
        free(hdr);
        return -1;
    }
    if (clen > 0) {
        char *body = (char *)malloc((size_t)clen + 1);
        if (!body || ssl_read_full(ssl, NULL, body, (size_t)clen) != 0) {
            free(body);
            free(hdr);
            return -1;
        }
        body[clen] = 0;
        *body_out = body;
    }
    *hdr_out = hdr;
    return 0;
}

static void serve_fd(pf_mock *m, int fd) {
    mbedtls_ssl_context ssl;
    bio_t bio;
    int which, ret;
    pthread_mutex_lock(&m->mu);
    which = m->cert_which;
    if (which < 0 || which > 2) which = 0;
    m->stats.accepts++;
    pthread_mutex_unlock(&m->mu);
    mbedtls_ssl_init(&ssl);
    bio.m = m;
    bio.fd = fd;
    if (mbedtls_ssl_setup(&ssl, &m->conf[which]) != 0) {
        mbedtls_ssl_free(&ssl);
        return;
    }
    mbedtls_ssl_set_bio(&ssl, &bio, bio_send, bio_recv, NULL);
    while ((ret = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        mbedtls_ssl_free(&ssl);
        return;
    }
    for (;;) {
        char method[8], path[MOCK_REQ_PATH_MAX];
        char *hdr = NULL, *body = NULL;
        if (mock_stopping(m)) break;
        if (read_http(&ssl, &hdr, &body, method, sizeof method, path, sizeof path) != 0) break;
        if (handle_request(m, &ssl, fd, method, path, hdr, body) != 0) {
            free(hdr);
            free(body);
            break;
        }
        free(hdr);
        free(body);
    }
    mbedtls_ssl_close_notify(&ssl);
    mbedtls_ssl_free(&ssl);
}

static void *https_thread(void *arg) {
    pf_mock *m = (pf_mock *)arg;
    note_tid(m);
    while (!mock_stopping(m)) {
        struct pollfd p;
        struct sockaddr_in in;
        socklen_t sl = sizeof in;
        int fd, listen_fd;
        if (hold_on(m)) {
            poll(NULL, 0, 100);
            continue;
        }
        listen_fd = fd_load(&m->https_fd);
        if (listen_fd < 0) break;
        p.fd = listen_fd;
        p.events = POLLIN;
        if (poll(&p, 1, 100) <= 0) continue;
        fd = accept(listen_fd, (struct sockaddr *)&in, &sl);
        if (fd < 0) continue;
        set_nb(fd);
        serve_fd(m, fd);
        close(fd);
    }
    return NULL;
}

static int write_text(const char *path, const char *s) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fputs(s, f) < 0) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int fmt_utc(time_t t, char *out, size_t n) {
    struct tm tm;
    if (!out || n < 16 || !gmtime_r(&t, &tm)) return -1;
    if (strftime(out, n, "%Y%m%d%H%M%SZ", &tm) != 15) return -1;
    return 0;
}

static int write_custom_certs(FILE *f, const pf_mock *m) {
    char leaf_nb[16], leaf_na_buf[16], mid_nb[16];
    const char *leaf_na = "20350101000000Z";
    time_t nb = m->opt.leaf_not_before ? m->opt.leaf_not_before : (time_t)1577836800LL;
    if (fmt_utc(nb, leaf_nb, sizeof leaf_nb) != 0) return -1;
    if (m->opt.leaf_not_after) {
        if (fmt_utc(m->opt.leaf_not_after, leaf_na_buf, sizeof leaf_na_buf) != 0) return -1;
        leaf_na = leaf_na_buf;
    }
    /* Fixed window. req -x509 -days stamps notBefore from the wall clock, and
       mbedtls checks that against the fake clock (PF_SOURCE_DATE_EPOCH + offset). */
    if (fputs(
            "set -eu\n"
            "openssl ecparam -name prime256v1 -genkey -noout -out ca.key\n"
            "openssl req -new -x509 -key ca.key -sha256 -subj /CN=pf1007-test-ca "
            "-not_before 20000101000000Z -not_after 20991231235959Z "
            "-addext basicConstraints=critical,CA:TRUE -out ca.crt\n"
            "openssl ecparam -name prime256v1 -genkey -noout -out other.key\n"
            "openssl req -new -x509 -key other.key -sha256 -subj /CN=pf1007-other-ca "
            "-not_before 20000101000000Z -not_after 20991231235959Z "
            "-addext basicConstraints=critical,CA:TRUE -out other.crt\n"
            "openssl ecparam -name prime256v1 -genkey -noout -out good.key\n"
            "openssl req -new -key good.key -subj /CN=qc.test.local "
            "-addext subjectAltName=DNS:qc.test.local,DNS:relay.test.local,DNS:share1.box.quickconnect.to,DNS:global.quickconnect.to,DNS:assets.test.local,DNS:objects.test.local "
            "-addext keyUsage=digitalSignature -addext extendedKeyUsage=serverAuth -out good.csr\n",
            f) < 0)
        return -1;
    if (m->opt.mid_not_before) {
        if (fmt_utc(m->opt.mid_not_before, mid_nb, sizeof mid_nb) != 0) return -1;
        if (fprintf(f,
                    "openssl ecparam -name prime256v1 -genkey -noout -out mid.key\n"
                    "openssl req -new -key mid.key -subj /CN=pf1007-test-mid "
                    "-addext basicConstraints=critical,CA:TRUE "
                    "-addext keyUsage=critical,keyCertSign,cRLSign -out mid.csr\n"
                    "openssl x509 -req -in mid.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
                    "-not_before %s -not_after %s -copy_extensions copy -out mid.crt\n"
                    "openssl x509 -req -in good.csr -CA mid.crt -CAkey mid.key -CAcreateserial -sha256 "
                    "-not_before %s -not_after %s -copy_extensions copy -out good.crt\n"
                    "cat good.crt mid.crt > chain.crt\n",
                    mid_nb, leaf_na, leaf_nb, leaf_na) < 0)
            return -1;
    } else if (fprintf(f,
                       "openssl x509 -req -in good.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
                       "-not_before %s -not_after %s -copy_extensions copy -out good.crt\n",
                       leaf_nb, leaf_na) < 0)
        return -1;
    if (m->opt.extra_not_before) {
        char extra_nb[16];
        if (fmt_utc(m->opt.extra_not_before, extra_nb, sizeof extra_nb) != 0) return -1;
        if (fprintf(f,
                    "openssl ecparam -name prime256v1 -genkey -noout -out extra.key\n"
                    "openssl req -new -key extra.key -subj /CN=pf1007-extra-unrelated -out extra.csr\n"
                    "openssl x509 -req -in extra.csr -signkey extra.key -sha256 "
                    "-not_before %s -not_after 20350101000000Z -out extra.crt\n",
                    extra_nb) < 0)
            return -1;
    }
    if (fputs(
            "openssl ecparam -name prime256v1 -genkey -noout -out exp.key\n"
            "openssl req -new -key exp.key -subj /CN=qc.test.local "
            "-addext subjectAltName=DNS:qc.test.local,DNS:relay.test.local,DNS:share1.box.quickconnect.to,DNS:global.quickconnect.to,DNS:assets.test.local,DNS:objects.test.local "
            "-addext keyUsage=digitalSignature -addext extendedKeyUsage=serverAuth -out exp.csr\n"
            "openssl x509 -req -in exp.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
            "-not_before 20190101000000Z -not_after 20200102000000Z -copy_extensions copy -out exp.crt\n"
            "openssl ecparam -name prime256v1 -genkey -noout -out wrong.key\n"
            "openssl req -new -key wrong.key -subj /CN=wrong.example "
            "-addext subjectAltName=DNS:wrong.example -addext keyUsage=digitalSignature "
            "-addext extendedKeyUsage=serverAuth -out wrong.csr\n"
            "openssl x509 -req -in wrong.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
            "-not_before 20200101000000Z -not_after 20350101000000Z -copy_extensions copy -out wrong.crt\n",
            f) < 0)
        return -1;
    return 0;
}

const char *pf_mock_openssl_log(void) {
    static char path[384];
    if (!path[0]) {
        if (pf_tmp_template(path, sizeof path, "pf1007-mock-openssl.log") != 0) {
            path[0] = 0;
            return "";
        }
    }
    return path;
}

static int make_certs(pf_mock *m) {
    char script[640];
    char cmd[1600];
    const char *log_path;
    int nw;
    int custom = m->opt.leaf_not_before || m->opt.leaf_not_after || m->opt.mid_not_before ||
                 m->opt.extra_not_before;
    /* Fixed window. req -x509 -days stamps notBefore from the wall clock, and
       mbedtls checks that against the fake clock (PF_SOURCE_DATE_EPOCH + offset). */
    const char *sh =
        "set -eu\n"
        "openssl ecparam -name prime256v1 -genkey -noout -out ca.key\n"
        "openssl req -new -x509 -key ca.key -sha256 -subj /CN=pf1007-test-ca "
        "-not_before 20000101000000Z -not_after 20991231235959Z "
        "-addext basicConstraints=critical,CA:TRUE -out ca.crt\n"
        "openssl ecparam -name prime256v1 -genkey -noout -out other.key\n"
        "openssl req -new -x509 -key other.key -sha256 -subj /CN=pf1007-other-ca "
        "-not_before 20000101000000Z -not_after 20991231235959Z "
        "-addext basicConstraints=critical,CA:TRUE -out other.crt\n"
        "openssl ecparam -name prime256v1 -genkey -noout -out good.key\n"
        "openssl req -new -key good.key -subj /CN=qc.test.local "
        "-addext subjectAltName=DNS:qc.test.local,DNS:relay.test.local,DNS:share1.box.quickconnect.to,DNS:global.quickconnect.to,DNS:assets.test.local,DNS:objects.test.local "
        "-addext keyUsage=digitalSignature -addext extendedKeyUsage=serverAuth -out good.csr\n"
        "openssl x509 -req -in good.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
        "-not_before 20200101000000Z -not_after 20350101000000Z -copy_extensions copy -out good.crt\n"
        "openssl ecparam -name prime256v1 -genkey -noout -out exp.key\n"
        "openssl req -new -key exp.key -subj /CN=qc.test.local "
        "-addext subjectAltName=DNS:qc.test.local,DNS:relay.test.local,DNS:share1.box.quickconnect.to,DNS:global.quickconnect.to,DNS:assets.test.local,DNS:objects.test.local "
        "-addext keyUsage=digitalSignature -addext extendedKeyUsage=serverAuth -out exp.csr\n"
        "openssl x509 -req -in exp.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
        "-not_before 20190101000000Z -not_after 20200102000000Z -copy_extensions copy -out exp.crt\n"
        "openssl ecparam -name prime256v1 -genkey -noout -out wrong.key\n"
        "openssl req -new -key wrong.key -subj /CN=wrong.example "
        "-addext subjectAltName=DNS:wrong.example -addext keyUsage=digitalSignature "
        "-addext extendedKeyUsage=serverAuth -out wrong.csr\n"
        "openssl x509 -req -in wrong.csr -CA ca.crt -CAkey ca.key -CAcreateserial -sha256 "
        "-not_before 20200101000000Z -not_after 20350101000000Z -copy_extensions copy -out wrong.crt\n";
    snprintf(script, sizeof script, "%s/mkcert.sh", m->dir);
    if (!custom) {
        if (write_text(script, sh) != 0) return -1;
    } else {
        FILE *cf = fopen(script, "wb");
        if (!cf) return -1;
        if (write_custom_certs(cf, m) != 0) {
            fclose(cf);
            return -1;
        }
        if (fclose(cf) != 0) return -1;
    }
    log_path = pf_mock_openssl_log();
    if (!log_path[0]) return -1;
    nw = snprintf(cmd, sizeof cmd, "cd '%s' && sh mkcert.sh >'%s' 2>&1", m->dir, log_path);
    if (nw < 0 || (size_t)nw >= sizeof cmd) return -1;
    pf_tmp_note(log_path);
    if (system(cmd) != 0) return -1;
    snprintf(m->ca_path, sizeof m->ca_path, "%s/ca.crt", m->dir);
    snprintf(m->wrong_ca, sizeof m->wrong_ca, "%s/other.crt", m->dir);
    return 0;
}

static int load_pem(const char *path, unsigned char **out, size_t *n) {
    FILE *f = fopen(path, "rb");
    long sz;
    unsigned char *b;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    sz = ftell(f);
    if (sz < 1 || sz > 100000) {
        fclose(f);
        return -1;
    }
    rewind(f);
    b = (unsigned char *)malloc((size_t)sz + 1);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        free(b);
        fclose(f);
        return -1;
    }
    fclose(f);
    b[sz] = 0;
    *out = b;
    *n = (size_t)sz + 1;
    return 0;
}

static int load_identity(pf_mock *m, int i, const char *crt, const char *key) {
    unsigned char *cb = NULL, *kb = NULL;
    size_t cn = 0, kn = 0;
    char cp[640], kp[640];
    snprintf(cp, sizeof cp, "%s/%s", m->dir, crt);
    snprintf(kp, sizeof kp, "%s/%s", m->dir, key);
    mbedtls_x509_crt_init(&m->crt[i]);
    mbedtls_pk_init(&m->key[i]);
    mbedtls_ssl_config_init(&m->conf[i]);
    if (load_pem(cp, &cb, &cn) != 0 || load_pem(kp, &kb, &kn) != 0) return -1;
    if (mbedtls_x509_crt_parse(&m->crt[i], cb, cn) != 0) return -1;
    if (mbedtls_pk_parse_key(&m->key[i], kb, kn, NULL, 0, mbedtls_ctr_drbg_random, &m->drbg) != 0)
        return -1;
    free(cb);
    free(kb);
    if (mbedtls_ssl_config_defaults(&m->conf[i], MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0)
        return -1;
    mbedtls_ssl_conf_rng(&m->conf[i], mbedtls_ctr_drbg_random, &m->drbg);
    if (mbedtls_ssl_conf_own_cert(&m->conf[i], &m->crt[i], &m->key[i]) != 0) return -1;
    return 0;
}

static int append_cert(pf_mock *m, int i, const char *crt) {
    unsigned char *cb = NULL;
    size_t cn = 0;
    char cp[640];
    int rc;
    snprintf(cp, sizeof cp, "%s/%s", m->dir, crt);
    if (load_pem(cp, &cb, &cn) != 0) return -1;
    rc = mbedtls_x509_crt_parse(&m->crt[i], cb, cn);
    free(cb);
    return rc == 0 ? 0 : -1;
}

int pf_mock_start(pf_mock **out, const char *dir, const pf_mock_opt *opt) {
    pf_mock *m;
    const unsigned char pers[] = "pf1007-mock";
    if (out) *out = NULL;
    if (!out || !dir || !opt) return -1;
    m = (pf_mock *)calloc(1, sizeof *m);
    if (!m) return -1;
    pthread_mutex_init(&m->mu, NULL);
    snprintf(m->dir, sizeof m->dir, "%s", dir);
    m->opt = *opt;
    m->list_101_left = opt->list_101 == 1 ? 1 : (opt->list_101 == 2 ? 1000000 : 0);
    m->dns_udp = m->dns_tcp = m->sntp_udp = m->https_fd = -1;
    if (make_certs(m) != 0) {
        pf_mock_stop(m);
        return -1;
    }
    psa_crypto_init();
    mbedtls_entropy_init(&m->entropy);
    mbedtls_ctr_drbg_init(&m->drbg);
    if (mbedtls_ctr_drbg_seed(&m->drbg, mbedtls_entropy_func, &m->entropy, pers, sizeof pers - 1) != 0) {
        pf_mock_stop(m);
        return -1;
    }
    if (load_identity(m, 0, m->opt.mid_not_before ? "chain.crt" : "good.crt", "good.key") != 0 ||
        load_identity(m, 1, "exp.crt", "exp.key") != 0 ||
        load_identity(m, 2, "wrong.crt", "wrong.key") != 0 ||
        (m->opt.extra_not_before && append_cert(m, 0, "extra.crt") != 0)) {
        pf_mock_stop(m);
        return -1;
    }
    m->ssl_ready = 1;
    {
        int udp = -1, tcp = -1, port = 0;
        if (pf_mock_bind_dns_pair(0, &udp, &tcp, &port) != 0) {
            pf_mock_stop(m);
            return -1;
        }
        fd_store(&m->dns_udp, udp);
        fd_store(&m->dns_tcp, tcp);
        m->dns_port = port;
    }
    fd_store(&m->sntp_udp, bind_udp(0, &m->sntp_port));
    fd_store(&m->https_fd, bind_tcp(0));
    if (fd_load(&m->dns_udp) < 0 || fd_load(&m->dns_tcp) < 0 || fd_load(&m->sntp_udp) < 0 ||
        fd_load(&m->https_fd) < 0) {
        pf_mock_stop(m);
        return -1;
    }
    {
        struct sockaddr_in in;
        socklen_t sl = sizeof in;
        if (getsockname(fd_load(&m->https_fd), (struct sockaddr *)&in, &sl) != 0) {
            pf_mock_stop(m);
            return -1;
        }
        m->https_port = ntohs(in.sin_port);
    }
    if (pthread_create(&m->dns_th, NULL, dns_thread, m) != 0) {
        pf_mock_stop(m);
        return -1;
    }
    m->dns_started = 1;
    if (pthread_create(&m->https_th, NULL, https_thread, m) != 0) {
        mock_request_stop(m);
        pf_mock_stop(m);
        return -1;
    }
    m->https_started = 1;
    for (;;) {
        int nready;
        pthread_mutex_lock(&m->mu);
        nready = m->n_tids;
        pthread_mutex_unlock(&m->mu);
        if (nready >= 2) break;
        poll(NULL, 0, 10);
    }
    *out = m;
    return 0;
}

void pf_mock_update(pf_mock *m, const pf_mock_opt *opt) {
    if (!m || !opt) return;
    pthread_mutex_lock(&m->mu);
    m->opt = *opt;
    m->list_101_left = opt->list_101 == 1 ? 1 : (opt->list_101 == 2 ? 1000000 : 0);
    pthread_mutex_unlock(&m->mu);
}

static int mock_own(pf_mock *m, unsigned char *p) {
    unsigned char **next;
    int cap;
    if (m->owned_n >= m->owned_cap) {
        cap = m->owned_cap > 0 ? m->owned_cap * 2 : 8;
        next = realloc(m->owned, (size_t)cap * sizeof *next);
        if (!next) return -1;
        m->owned = next;
        m->owned_cap = cap;
    }
    m->owned[m->owned_n++] = p;
    return 0;
}

static void mock_free_owned(pf_mock *m) {
    int i;
    for (i = 0; i < m->owned_n; i++) free(m->owned[i]);
    free(m->owned);
    m->owned = NULL;
    m->owned_n = 0;
    m->owned_cap = 0;
}

void pf_mock_set_release(pf_mock *m, const pf_mock_release *rel) {
    pf_mock_release copy;
    unsigned char *fresh[PF_MOCK_REL_ROUTES];
    int nfresh = 0;
    int i, n, stored;
    if (!m) return;
    if (!rel) {
        pthread_mutex_lock(&m->mu);
        memset(&m->rel, 0, sizeof m->rel);
        pthread_mutex_unlock(&m->mu);
        return;
    }
    copy = *rel;
    n = copy.n_routes;
    if (n < 0) n = 0;
    if (n > PF_MOCK_REL_ROUTES) n = PF_MOCK_REL_ROUTES;
    for (i = 0; i < PF_MOCK_REL_ROUTES; i++) {
        pf_mock_rel_route *rt = &copy.route[i];
        unsigned char *p;
        if (i >= n || !rt->body || rt->body_len <= 0) {
            rt->body = NULL;
            continue;
        }
        p = malloc((size_t)rt->body_len);
        if (!p) {
            while (nfresh > 0) free(fresh[--nfresh]);
            return;
        }
        memcpy(p, rt->body, (size_t)rt->body_len);
        rt->body = p;
        fresh[nfresh++] = p;
    }
    pthread_mutex_lock(&m->mu);
    stored = 0;
    for (i = 0; i < nfresh; i++) {
        if (mock_own(m, fresh[i]) != 0) break;
        stored++;
    }
    if (stored != nfresh) {
        for (i = stored; i < nfresh; i++) free(fresh[i]);
        pthread_mutex_unlock(&m->mu);
        return;
    }
    m->rel = copy;
    pthread_mutex_unlock(&m->mu);
}

void pf_mock_reset_stats(pf_mock *m) {
    if (!m) return;
    pthread_mutex_lock(&m->mu);
    memset(&m->stats, 0, sizeof m->stats);
    pthread_mutex_unlock(&m->mu);
}

void pf_mock_copy_stats(pf_mock *m, pf_mock_stats *out) {
    if (!m || !out) return;
    pthread_mutex_lock(&m->mu);
    *out = m->stats;
    pthread_mutex_unlock(&m->mu);
}

void pf_mock_use_cert(pf_mock *m, int which) {
    if (!m) return;
    pthread_mutex_lock(&m->mu);
    m->cert_which = which;
    pthread_mutex_unlock(&m->mu);
}

void pf_mock_https_hold(pf_mock *m, int hold) {
    if (!m) return;
    __atomic_store_n(&m->https_hold, hold ? 1 : 0, __ATOMIC_RELEASE);
}

int pf_mock_https_port(const pf_mock *m) { return m ? m->https_port : 0; }
int pf_mock_dns_port(const pf_mock *m) { return m ? m->dns_port : 0; }
int pf_mock_sntp_port(const pf_mock *m) { return m ? m->sntp_port : 0; }
const char *pf_mock_ca_path(const pf_mock *m) { return m ? m->ca_path : ""; }

int pf_mock_arm_ca(const pf_mock *m) {
    const char *path = pf_mock_ca_path(m);
    FILE *f;
    unsigned char *buf = NULL;
    unsigned char dig[32];
    long sz;
    size_t n;
    if (!path || !path[0]) {
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    f = fopen(path, "rb");
    if (!f) {
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    sz = ftell(f);
    if (sz <= 0 || sz > 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz || mbedtls_sha256(buf, n, dig, 0) != 0) {
        free(buf);
        pf_ca_test_hook(NULL, NULL, 0);
        return -1;
    }
    free(buf);
    pf_ca_test_hook(path, dig, 1);
    return 0;
}
const char *pf_mock_wrong_ca_path(const pf_mock *m) { return m ? m->wrong_ca : ""; }

int pf_mock_socket_inodes(const pf_mock *m, unsigned long *out, int cap) {
    int fds[4];
    int i, n = 0;
    if (!m || !out || cap < 1) return 0;
    fds[0] = fd_load((int *)&m->dns_udp);
    fds[1] = fd_load((int *)&m->dns_tcp);
    fds[2] = fd_load((int *)&m->sntp_udp);
    fds[3] = fd_load((int *)&m->https_fd);
    for (i = 0; i < 4 && n < cap; i++) {
        struct stat st;
        if (fds[i] >= 0 && fstat(fds[i], &st) == 0) out[n++] = st.st_ino;
    }
    return n;
}

int pf_mock_tids(const pf_mock *m, int *out, int cap) {
    int n, i;
    if (!m || !out || cap < 1) return 0;
    pthread_mutex_lock((pthread_mutex_t *)&m->mu);
    n = m->n_tids < cap ? m->n_tids : cap;
    for (i = 0; i < n; i++) out[i] = m->tids[i];
    pthread_mutex_unlock((pthread_mutex_t *)&m->mu);
    return n;
}

void pf_mock_stop(pf_mock *m) {
    int i;
    if (!m) return;
    mock_request_stop(m);
    fd_close(&m->https_fd);
    fd_close(&m->dns_udp);
    fd_close(&m->dns_tcp);
    fd_close(&m->sntp_udp);
    if (m->dns_started) {
        pthread_join(m->dns_th, NULL);
        m->dns_started = 0;
    }
    if (m->https_started) {
        pthread_join(m->https_th, NULL);
        m->https_started = 0;
    }
    /* Joined, so no request still reads a route body. */
    mock_free_owned(m);
    if (m->ssl_ready) {
        for (i = 0; i < 3; i++) {
            mbedtls_ssl_config_free(&m->conf[i]);
            mbedtls_x509_crt_free(&m->crt[i]);
            mbedtls_pk_free(&m->key[i]);
        }
        mbedtls_ctr_drbg_free(&m->drbg);
        mbedtls_entropy_free(&m->entropy);
    }
    pthread_mutex_destroy(&m->mu);
    free(m);
}
