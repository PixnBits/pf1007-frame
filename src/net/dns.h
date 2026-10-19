#ifndef PF_NET_DNS_H
#define PF_NET_DNS_H

#include <stddef.h>
#include <stdint.h>

enum {
    PF_DNS_OK = 0,
    PF_DNS_NO_RESOLVER = 1,
    PF_DNS_FAIL = 2,
    PF_DNS_TIMEOUT = 3,
    PF_DNS_BAD = 4
};

enum { PF_DNS_TTL_CAP = 300, PF_DNS_CNAME_MAX = 8, PF_DNS_NS_MAX = 3 };

typedef struct {
    int family; /* AF_INET or AF_INET6 */
    unsigned char addr[16];
    int addr_len;
    uint32_t ttl; /* min(answer, PF_DNS_TTL_CAP) */
} pf_dns_addr;

typedef struct {
    /* NULL reads /etc/resolv.conf. An empty file is PF_DNS_NO_RESOLVER. */
    const char *resolv_path;
    /* Off unless set. Never a compiled-in public resolver. */
    int allow_explicit;
    const char *explicit_ns;
    int timeout_ms; /* 0 -> 2000 */
    int retries;    /* 0 -> 2 */
    int (*cancel)(void);
} pf_dns_cfg;

/* A and AAAA. CNAME chains stop at PF_DNS_CNAME_MAX. */
int pf_dns_resolve(const pf_dns_cfg *cfg, const char *name,
                   pf_dns_addr *out, int cap, int *n);

/* One datagram. 1 truncated, 0 usable, -1 rejected.
   A rejected packet leaves *n and cname unchanged. */
int pf_dns_parse_response(const uint8_t *pkt, size_t len, uint16_t id,
                          const char *qname, int qtype,
                          char *cname, size_t cname_n,
                          pf_dns_addr *out, int cap, int *n);

#endif
