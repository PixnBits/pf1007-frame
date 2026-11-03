#ifndef PF_ZONE_H
#define PF_ZONE_H

#include <time.h>

/* Local civil time for the zones the settings UI offers.
   The frame image has no zoneinfo. The token is matched exactly against
   the in-repo table. It is never passed to tzset or setenv.
   Returns 0 and fills out. *utc_label is 1 when zone is unknown: out is
   UTC and the caller should say so. *utc_label may be NULL.
   Etc/UTC is known, so *utc_label stays 0. */
int pf_zone_local(const char *zone, time_t utc, struct tm *out, int *utc_label);

/* Inverse of pf_zone_local for the same table. Unknown zones are UTC.
   0 on success. A spring-forward gap uses the daylight offset. */
int pf_zone_utc(const char *zone, const struct tm *local, time_t *out);
int pf_zone_count(void);
const char *pf_zone_name(int index);

#endif
