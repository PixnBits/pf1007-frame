#ifndef PF_SHARE_LINK_H
#define PF_SHARE_LINK_H

/* Local check for a Synology Photos share link.
   Trim the ends, and if there is no scheme prepend https://.
   Then apply the documented relay-only rules (QuickConnect host,
   /mo/sharing/<code> or /photo/mo/sharing/<code>, code 6–64).
   Unify this with pf_synology_parse_share_url when that branch merges.
   Nothing here logs the link or a password. */

typedef enum {
    PF_LINK_OK = 0,
    PF_LINK_BAD = 1,
    PF_LINK_GOFILE = 2,
    PF_LINK_NOT_SUPPORTED = 3
} pf_link_status_t;

typedef struct {
    char url[257];
    char qc_id[64];
    char host[254];
    char code[65];
} pf_share_link_t;

/* On every failure the output struct is zeroed. */
pf_link_status_t pf_share_link_normalize(const char *raw, pf_share_link_t *out);

#endif
