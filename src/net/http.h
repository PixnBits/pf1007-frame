#ifndef PF_NET_HTTP_H
#define PF_NET_HTTP_H

#include "dns.h"

#include <stdio.h>
#include <time.h>

/* HTTP/1.1 over TLS. The CA bundle is the pinned path in ca.h; this client
   does not take a bundle path. A GET may follow at most three redirects,
   and only to the same host and the same port. A non-GET follows only 307
   and 308, at most two of them per request, and resends the same method,
   the caller headers, and the body. 301, 302, 303, and any other 3xx on a
   non-GET are refused. An absolute URL that omits the port means port 443,
   so it does not match another port. A port is digits only, from 1 to
   65535, with no leading zero, and ends at the path. Userinfo (an @ in
   the authority) is refused. Relative redirects keep the current host and
   port. Location must be printable ASCII, an absolute path, or an https
   URL. http:// is refused. A NUL in a status or header line is a protocol
   error. A header line the client does not use may be longer than the
   line buffer; the rest is discarded and still counts toward the
   header-block cap. An oversized status line, or an oversized header the
   client does use, is a protocol error. More than one Location in one
   response is a protocol error. A 1xx interim response clears that count.
   redirect_host_ok NULL keeps
   every method on the host given at open. When it is set, a non-GET 307
   or 308 may move only if the name is an LDH hostname and the callback
   returns 1. The callback runs before any dial of the new host. A handle
   may change host once. ASCII case, and one trailing dot, are the same
   host and do not spend that move. A second cross-host redirect is refused
   and is not dialed. If the request that moved fails after the move, the host is
   put back and the move stays spent. A move that finishes sticks for
   later requests on that handle. A refused hop is not dialed. A 1xx
   status is not the final response. Set-Cookie is parsed only for the
   name sharing_sid. get_hosts NULL keeps that GET rule, and
   max_get_redirects is ignored. When get_hosts is set, a GET may follow
   a redirect onto another host only if the name is on that list. The
   match is exact: ASCII case and one trailing dot are the same host,
   and there is no wildcard. The target must be an LDH hostname, https,
   with no userinfo, and the handle's port. At most two host changes are
   followed in one request, and a request never returns to a host it
   already left. A miss returns PF_HTTP_REDIRECT before any dial. The
   list pointer must stay valid until pf_https_close. With the list set,
   at most four redirects are followed. max_get_redirects of 1..4 lowers
   that cap. 0 and any value above 4 mean four. The list does not change
   non-GET redirects. */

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
    const pf_dns_cfg *dns;
    int (*cancel)(void);
    int connect_ms; /* 0 -> 10000 */
    int read_ms;    /* 0 -> 20000 */
    int total_ms;   /* 0 -> 60000 */
    /* 1 for global.quickconnect.to and the relay. After a verified
       handshake the client passes the verified chain's latest notBefore
       to the floor helper. The clock is not that value. Other callers
       leave this 0. */
    int note_verified_time;
    /* NULL: every method stays on the host given at open. Non-NULL: a
       non-GET 307 or 308 may move when this returns 1. Called with an LDH
       hostname, before the dial. GET ignores it. One cross-host move per
       handle. ASCII case and one trailing dot do not spend it. The ctx
       pointer must stay valid until pf_https_close. */
    int (*redirect_host_ok)(const char *host, void *ctx);
    void *redirect_ctx;
    /* NULL: GET stays on the open host (at most three same-host
       redirects). Non-NULL: NULL-terminated exact-match hostnames a GET
       may move to. See the comment above. The pointer must stay valid
       until pf_https_close. */
    const char *const *get_hosts;
    /* Used only when get_hosts is set. 0 means four redirects. 1..4
       lowers the cap. Above 4 is four. Ignored when get_hosts is NULL. */
    int max_get_redirects;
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
    /* 0 when the response has no Date or the value is not one IMF-fixdate
       (Sun, 06 Nov 1994 08:49:37 GMT). Obsolete dates are ignored.
       A second Date header is a protocol error. This is not applied here. */
    time_t date_unix;
} pf_http_resp;

int pf_https_open(pf_https **out, const pf_https_cfg *cfg);
int pf_https_request(pf_https *c, const pf_http_req *req, pf_http_resp *resp);
void pf_https_close(pf_https *c);

/* 0 when val is digits only and fits in size_t. Trailing junk is refused. */
int pf_http_parse_content_length(const char *val, size_t *out);

/* 0 and *out set. IMF-fixdate only, GMT, weekday must match, seconds 00-59.
   No leading or trailing junk. Leap seconds and obsolete formats are refused. */
int pf_http_parse_date(const char *val, time_t *out);

/* 0 relative absolute-path. 1 absolute https, same host and port. -1 refuse.
   The whole Location value must be printable ASCII (0x21–0x7E).
   The port, when present, is digits only in 1..65535, with no leading
   zero, and stops at the path. */
int pf_http_redirect_path(const char *loc, const char *host, int port,
                          char *path, size_t path_n);

#endif
