#ifndef PF_TZ_PLACES_H
#define PF_TZ_PLACES_H

/* Compiled from data/tz-locations.csv. Lookup is the saved zone token. */

typedef struct {
    const char *tz;
    const char *city;
    double lat;
    double lon;
    int kind_none;
} pf_tz_place;

const pf_tz_place *pf_tz_lookup(const char *tz);
int pf_tz_count(void);
const pf_tz_place *pf_tz_at(int index);

#endif
