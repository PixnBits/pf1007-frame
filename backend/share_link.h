#ifndef PF_SHARE_LINK_H
#define PF_SHARE_LINK_H

#include <stddef.h>

/* Local check for a Synology Photos share link.
   Trim the ends, and if there is no scheme prepend https://.
   Then apply the documented relay-only rules (QuickConnect host,
   /mo/sharing/<code> or /photo/mo/sharing/<code>, code 6–64).
   pf_share_url_classify is that check with no trim and no added scheme.
   The fetcher calls it. Nothing here logs the link or a password. */

typedef enum {
    PF_LINK_OK = 0,
    PF_LINK_BAD = 1,
    PF_LINK_GOFILE = 2,
    PF_LINK_NOT_SUPPORTED = 3
} pf_link_status_t;

/* Same integers the fetcher returns. Not the PF_LINK_* order. */
enum {
    PF_SHARE_URL_OK = 0,
    PF_SHARE_URL_BAD = 1,
    PF_SHARE_URL_NOT_SUPPORTED = 2,
    PF_SHARE_URL_GOFILE = 3
};

typedef struct {
    char url[257];
    char qc_id[64];
    char host[254];
    char code[65];
} pf_share_link_t;

/* On every failure the output struct is zeroed. */
pf_link_status_t pf_share_link_normalize(const char *raw, pf_share_link_t *out);

/* No trim and no added scheme. A leading space is rejected.
   Zeroes qc_id and sharing_id on failure. host may be NULL.
   qc_n must be at least 64 and sharing_n at least 65 when those pointers are set. */
int pf_share_url_classify(const char *url, char *qc_id, size_t qc_n,
                          char *sharing_id, size_t sharing_n,
                          char *host_out, size_t host_n);

#endif
