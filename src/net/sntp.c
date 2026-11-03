#define _GNU_SOURCE
#include "sntp.h"

#include "clock.h"
#include "log.h"
#include "netup.h"
#include "timepol.h"
#include "udp_ephemeral.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static int one_addr(const pf_dns_addr *a, int port, int timeout_ms, time_t *out) {
    struct sockaddr_storage ss;
    socklen_t sl;
    uint8_t q[48], r[48];
    int fd, pr, n;
    struct pollfd p;
    if (a->family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)&ss;
        memset(&ss, 0, sizeof ss);
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        memcpy(&in->sin_addr, a->addr, 4);
        sl = sizeof *in;
    } else if (a->family == AF_INET6) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&ss;
        memset(&ss, 0, sizeof ss);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        memcpy(&in6->sin6_addr, a->addr, 16);
        sl = sizeof *in6;
    } else {
        return PF_SNTP_FAIL;
    }
    memset(q, 0, sizeof q);
    q[0] = 0x23; /* version 4, client mode */
    if (pf_random(q + 40, 8) != 0) return PF_SNTP_FAIL;
    if (q[40] == 0 && q[41] == 0 && q[42] == 0 && q[43] == 0) q[43] = 1;
    fd = pf_udp_connect((struct sockaddr *)&ss, sl);
    if (fd < 0) return PF_SNTP_FAIL;
    if (send(fd, q, sizeof q, MSG_NOSIGNAL) != (ssize_t)sizeof q) {
        close(fd);
        return PF_SNTP_FAIL;
    }
    p.fd = fd;
    p.events = POLLIN;
    pr = poll(&p, 1, timeout_ms > 0 ? timeout_ms : 2000);
    if (pr == 0) {
        close(fd);
        return PF_SNTP_TIMEOUT;
    }
    if (pr < 0) {
        close(fd);
        return PF_SNTP_FAIL;
    }
    n = (int)recv(fd, r, sizeof r, 0);
    close(fd);
    if (n != 48) return PF_SNTP_FAIL;
    /* LI=3 is the alarm: the server says its clock is not synchronised. */
    if ((r[0] >> 6) == 3) return PF_SNTP_FAIL;
    if ((r[0] & 0x07) != 4) return PF_SNTP_FAIL;
    if (r[1] < 1 || r[1] > 15) return PF_SNTP_FAIL;
    if (memcmp(r + 24, q + 40, 8) != 0) return PF_SNTP_FAIL;
    if (r[40] == 0 && r[41] == 0 && r[42] == 0 && r[43] == 0 &&
        r[44] == 0 && r[45] == 0 && r[46] == 0 && r[47] == 0)
        return PF_SNTP_FAIL;
    {
        uint32_t sec = rd32(r + 40);
        time_t unix_s = 0;
        time_t floor = 0;
        time_t upper;
        if (pf_time_floor_read(&floor) != 0) return PF_SNTP_FAIL;
        if (floor < (time_t)PF_SOURCE_DATE_EPOCH) floor = (time_t)PF_SOURCE_DATE_EPOCH;
        if (pf_ntp_unix(sec, floor, &unix_s) != 0) return PF_SNTP_IMPLAUSIBLE;
        upper = (time_t)PF_SOURCE_DATE_EPOCH + (time_t)PF_TIME_HORIZON;
        if (unix_s < (time_t)PF_SOURCE_DATE_EPOCH || unix_s > upper) return PF_SNTP_IMPLAUSIBLE;
        if (out) *out = unix_s;
    }
    return PF_SNTP_OK;
}

int pf_time_apply_sample(time_t unix_s, time_t *stepped_to) {
    time_t now, floor = 0, upper;
    long long skew;
    if (stepped_to) *stepped_to = 0;
    upper = (time_t)PF_SOURCE_DATE_EPOCH + (time_t)PF_TIME_HORIZON;
    if (unix_s < (time_t)PF_SOURCE_DATE_EPOCH || unix_s > upper) return PF_SNTP_IMPLAUSIBLE;
    now = pf_clock_now();
    if (pf_time_floor_read(&floor) != 0) return PF_SNTP_FAIL;
    if (pf_time_policy(now, unix_s, floor, (time_t)PF_SOURCE_DATE_EPOCH) != PF_TIME_OK)
        return PF_SNTP_IMPLAUSIBLE;
    skew = (long long)unix_s - (long long)now;
    if (skew < 0) skew = -skew;
    if (skew <= 1 && pf_clock_ready()) {
        if (stepped_to) *stepped_to = now;
        return PF_SNTP_UNCHANGED;
    }
    if (pf_clock_set(unix_s) != 0) return PF_SNTP_DENIED;
    /* Pending only. A later verified handshake clears this. This sample
       is not the floor, and one sample does not confirm itself.
       An HTTPS Date header uses this path and must not mark the clock
       trusted. pf_sntp_sync notes trust after OK or UNCHANGED. */
    pf_time_pending_store(unix_s);
    if (stepped_to) *stepped_to = unix_s;
    return PF_SNTP_OK;
}

static int take_samples(const pf_dns_addr *a, int port, int timeout, int repeats,
                        time_t *samples, int *n_samples, int *last, int (*cancel)(void)) {
    int q;
    int nrep = repeats > 1 ? repeats : 1;
    if (nrep > 3) nrep = 3;
    for (q = 0; q < nrep && *n_samples < 3; q++) {
        time_t sample = 0;
        if (cancel && cancel()) return -1;
        *last = one_addr(a, port, timeout, &sample);
        if (*last != PF_SNTP_OK) return 0;
        samples[(*n_samples)++] = sample;
    }
    return 0;
}

int pf_sntp_sync(const pf_sntp_cfg *cfg, time_t *stepped_to) {
    static const char *k_pool[3] = {
        "0.pool.ntp.org", "1.pool.ntp.org", "2.pool.ntp.org"
    };
    time_t samples[3];
    int n_samples = 0;
    int n_hosts, h, port, timeout, last = PF_SNTP_FAIL;
    time_t target = 0;
    int cluster, per = 1;
    if (stepped_to) *stepped_to = 0;
    n_hosts = (cfg && cfg->n_hosts > 0) ? cfg->n_hosts : 0;
    if (n_hosts > 3) n_hosts = 3;
    port = (cfg && cfg->port > 0) ? cfg->port : 123;
    timeout = (cfg && cfg->timeout_ms > 0) ? cfg->timeout_ms : 2000;
    if (n_hosts == 0) n_hosts = 3;
    if (n_hosts == 1 && cfg && cfg->repeats > 1) per = cfg->repeats;
    for (h = 0; h < n_hosts && n_samples < 3; h++) {
        const char *host;
        pf_dns_cfg dns;
        pf_dns_addr addrs[4];
        unsigned char lit[4];
        int an = 0, i, st, before;
        if (cfg && cfg->n_hosts > 0)
            host = (cfg->hosts[h] && cfg->hosts[h][0]) ? cfg->hosts[h] : NULL;
        else
            host = k_pool[h];
        if (!host) continue;
        if (cfg && cfg->cancel && cfg->cancel()) return PF_SNTP_FAIL;
        if (pf_net_ipv4_literal(host, lit)) {
            pf_dns_addr one;
            memset(&one, 0, sizeof one);
            one.family = AF_INET;
            memcpy(one.addr, lit, 4);
            one.addr_len = 4;
            if (take_samples(&one, port, timeout, per, samples, &n_samples, &last,
                             cfg ? cfg->cancel : NULL) != 0)
                return PF_SNTP_FAIL;
            continue;
        }
        memset(&dns, 0, sizeof dns);
        if (cfg) {
            dns.resolv_path = cfg->resolv_path;
            dns.allow_explicit = cfg->allow_explicit;
            dns.explicit_ns = cfg->explicit_ns;
            dns.timeout_ms = cfg->timeout_ms;
            dns.cancel = cfg->cancel;
        }
        st = pf_dns_resolve(&dns, host, addrs, 4, &an);
        if (st == PF_DNS_NO_RESOLVER) {
            pf_logf("sntp no resolver");
            return PF_SNTP_FAIL;
        }
        if (st != PF_DNS_OK || an < 1) {
            last = PF_SNTP_FAIL;
            continue;
        }
        if (an > 3) an = 3;
        before = n_samples;
        for (i = 0; i < an && n_samples == before; i++) {
            if (take_samples(&addrs[i], port, timeout, per, samples, &n_samples, &last,
                             cfg ? cfg->cancel : NULL) != 0)
                return PF_SNTP_FAIL;
        }
    }
    cluster = pf_time_cluster(samples, n_samples, &target);
    if (cluster < 2) {
        if (n_samples < 2 && last == PF_SNTP_IMPLAUSIBLE)
            pf_logf("sntp sample before build date");
        else if (last == PF_SNTP_TIMEOUT) pf_logf("sntp timeout");
        else pf_logf("sntp failed");
        return n_samples < 2 ? (last == PF_SNTP_OK ? PF_SNTP_FAIL : last) : PF_SNTP_FAIL;
    }
    {
        int ar = pf_time_apply_sample(target, stepped_to);
        if (ar == PF_SNTP_OK || ar == PF_SNTP_UNCHANGED) pf_clock_note_ntp();
        if (ar == PF_SNTP_IMPLAUSIBLE) pf_logf("sntp sample outside policy");
        else if (ar == PF_SNTP_UNCHANGED) pf_logf("sntp clock within 1s");
        else if (ar == PF_SNTP_DENIED) pf_logf("sntp step denied");
        else if (ar == PF_SNTP_OK) pf_logf("sntp clock stepped");
        return ar;
    }
}
