#ifndef PF_MOCK_NET_H
#define PF_MOCK_NET_H

#include <stddef.h>
#include <time.h>

/* In-process DNS, SNTP, and HTTPS stand-in for tests. It listens on
   127.0.0.1 only. The frame image does not compile this file.
   pthreads share one file table, so the socket test ignores the inodes
   from pf_mock_socket_inodes rather than a thread id. */

typedef struct pf_mock pf_mock;

typedef struct {
    const char *sharing_id;
    const char *password;
    const char *sid;
    int login_code;       /* 0 ok, 1001 wrong password, any other code when the password and id match */
    int serv_errno;       /* non-zero: Serv.php errno, which the client treats as relay down */
    int list_101;         /* 0 off, 1 once, 2 always */
    int n_items;
    int video_last;
    int png_id;           /* 0 off; this id returns a PNG body */
    int png_name_id;      /* 0 off; PNG filename, JPEG body, image/png type */
    int png_all;          /* every thumbnail is a PNG body */
    int omit_id;          /* 0 off */
    int changed_id;       /* 0 off */
    int cache_gen;
    int fail_list_offset; /* -1 off; HTTP 500 when offset >= this */
    const unsigned char *jpeg;
    size_t jpeg_len;
    const unsigned char *png;
    size_t png_len;
    int sntp_mode;
    int sntp_stratum;
    int sntp_bad_origin;
    int sntp_zero_tx;
    /* Leap indicator, 0..3. 3 is the alarm (clock not synchronised). */
    int sntp_li;
    time_t sntp_unix;
    /* 0 omits Date. Non-zero sends one IMF-fixdate on replies from reply(). */
    time_t http_date;
    /* 0 keeps the fixed test dates (leaf notBefore 2020-01-01, notAfter 2035-01-01).
       leaf_not_before / leaf_not_after override those dates.
       mid_not_before non-zero adds an intermediate with that notBefore and
       sends leaf plus intermediate. The trust anchor stays the test root. */
    time_t leaf_not_before;
    time_t leaf_not_after;
    time_t mid_not_before;
    /* Non-zero appends an unrelated self-signed certificate with this
       notBefore onto the good chain. The test CA does not sign it. */
    time_t extra_not_before;
    /* Non-zero: the login POST is answered directly. Zero (the default)
       307s the first unmarked login to the same host. */
    int login_redirect_off;
} pf_mock_opt;

typedef struct {
    int accepts;
    int logins;
    int password_ok;
    int lists;
    int thumbs;
    int offsets[8];
    int n_offsets;
    int thumb_count[512];
    int dns_tcp;
    int hit_cross;
    int hit_done;
    int hit_post;
    int hit_omit;
    /* Copied from the requests. Empty until that request is seen. */
    char seen_server_id[80];
    char seen_server_qc[80];
    char seen_login_sharing[80];
    char seen_hdr_sharing[80];
    char seen_query_sharing[80];
    int login_redirects;
    int hit_land;
    int hit_forbid;
    int hit_r3;
    int hit_r3_last;
    int hit_r2;
    int hit_r2_last;
    /* UDP queries of at least 48 bytes. Short recv does not count. */
    int sntp_queries;
    char seen_land_method[8];
    char seen_land_host[128];
    char seen_land_body[192];
    int seen_land_len;
    /* Release-server routes. Existing handlers do not touch these. */
    int hit_rel;
    int hit_rel_body;
} pf_mock_stats;

enum { PF_MOCK_REL_ROUTES = 16 };

/* One exact-path GET route. stall_after < 0 and truncate_at < 0 are off.
   Zero those two after memset: 0 means "stall after the headers" and
   "send no body". kind 0 is unused, 1 is a redirect (location is the
   raw URL, status 0 means 302), 2 is a body. slice 0 means 512. */
typedef struct {
    char path[160];
    int kind;
    int status;
    char location[384];
    int body_len;
    int chunked;
    int stall_after;
    int truncate_at;
    int gap_ms;
    int slice;
    unsigned char fill;
    /* NULL repeats fill for body_len bytes. Non-NULL is body_len bytes.
       pf_mock_set_release copies them and keeps the copy until
       pf_mock_stop has joined the HTTPS thread. The caller may leave
       scope after set_release returns. memset leaves this NULL. */
    const unsigned char *body;
} pf_mock_rel_route;

typedef struct {
    int on;
    int n_routes;
    pf_mock_rel_route route[PF_MOCK_REL_ROUTES];
} pf_mock_release;

/* Bind DNS UDP and TCP on one 127.0.0.1 port. prefer_port 0 lets the
   kernel choose; a positive port is tried first. EADDRINUSE retries
   with a new ephemeral port, a few times, then fails. Other bind errors
   fail immediately. The caller owns both fds on success. */
int pf_mock_bind_dns_pair(int prefer_port, int *udp_fd, int *tcp_fd, int *out_port);
int pf_mock_start(pf_mock **out, const char *dir, const pf_mock_opt *opt);
void pf_mock_update(pf_mock *m, const pf_mock_opt *opt);
/* NULL clears release mode. pf_mock_update does not. */
void pf_mock_set_release(pf_mock *m, const pf_mock_release *rel);
void pf_mock_reset_stats(pf_mock *m);
void pf_mock_copy_stats(pf_mock *m, pf_mock_stats *out);
void pf_mock_use_cert(pf_mock *m, int which); /* 0 good, 1 expired, 2 wrong name */
/* 1: the HTTPS thread accepts nothing. An in-flight client times out. */
void pf_mock_https_hold(pf_mock *m, int hold);
int pf_mock_https_port(const pf_mock *m);
int pf_mock_dns_port(const pf_mock *m);
int pf_mock_sntp_port(const pf_mock *m);
const char *pf_mock_ca_path(const pf_mock *m);
/* openssl transcript for make_certs. Under TMPDIR, swept with the test. */
const char *pf_mock_openssl_log(void);
/* Points the CA hook at this mock's CA and its sha256. 0 armed, -1 failed. */
int pf_mock_arm_ca(const pf_mock *m);
const char *pf_mock_wrong_ca_path(const pf_mock *m);
int pf_mock_tids(const pf_mock *m, int *out, int cap);
/* Inodes of the harness listen/UDP sockets. Threads share one fd table,
   so a tid check cannot isolate them. The socket test ignores these. */
int pf_mock_socket_inodes(const pf_mock *m, unsigned long *out, int cap);
void pf_mock_stop(pf_mock *m);

#endif
