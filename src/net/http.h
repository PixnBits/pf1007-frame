#ifndef PF_NET_HTTP_H
#define PF_NET_HTTP_H

#include "dns.h"

#include <stdio.h>

/* HTTP/1.1 over TLS. POST redirects are refused. A GET may follow at most
   three redirects, and only to the same host and the same port. An absolute
   URL that omits the port means port 443, so it does not match another port.
   Relative redirects keep the current host and port. http:// is refused.
   Set-Cookie is parsed only for the name sharing_sid. */

enum {
    PF_HTTP_OK = 0,
    PF_HTTP_CLOCK = 1,
    PF_HTTP_NO_RESOLVER = 2,
    PF_HTTP_DNS = 3,
    PF_HTTP_TLS = 4,
    PF_HTTP_TIMEOUT = 5,
    PF_HTTP_PROTO = 6,
    PF_HTTP_REDIRECT = 7,
    PF_HTTP_CANCEL = 8,
    PF_HTTP_IO = 9,
    PF_HTTP_TOO_LARGE = 10
};

typedef struct pf_https pf_https;

typedef struct {
    const char *host;
    int port; /* 0 -> 443 */
    const char *ca_path;
    const pf_dns_cfg *dns;
    int (*cancel)(void);
    int connect_ms; /* 0 -> 10000 */
    int read_ms;    /* 0 -> 20000 */
    int total_ms;   /* 0 -> 60000 */
} pf_https_cfg;

typedef struct {
    const char *method; /* "GET" or "POST" */
    const char *path;   /* begins with / */
    const char *content_type;
    const char *body;
    size_t body_len;
    /* Each line already ends with CRLF. Not logged. */
    const char *extra_headers;
    FILE *out_file;     /* body streamed here when non-NULL */
    char *out_mem;      /* used when out_file is NULL */
    size_t out_cap;
    size_t max_body;    /* 0 -> 1 MiB for memory, 16 MiB for a file */
} pf_http_req;

typedef struct {
    int status;
    char sharing_sid[128];
    int have_sid;
    size_t body_len;
    /* Media type only, lowercased, cut at ';'. Stored for the body check.
       Not logged. */
    char content_type[64];
} pf_http_resp;

int pf_https_open(pf_https **out, const pf_https_cfg *cfg);
int pf_https_request(pf_https *c, const pf_http_req *req, pf_http_resp *resp);
void pf_https_close(pf_https *c);

#endif
