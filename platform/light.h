#ifndef PF_LIGHT_H
#define PF_LIGHT_H

/* Fake light sensor. No /sys and no LRADC.
   raw is 0..63, or < 0 when there is no reading.
   Day: L <= 26 -> 50%, L >= 60 -> 100%, linear between.
   Night: min(that curve, 35%) and at least 8%.
   No reading: 35% at night, 80% by day.
   The 5 s median, EMA, and theme hysteresis are not applied here. */

typedef struct pf_light pf_light_t;

pf_light_t *pf_light_fake(void);
void pf_light_free(pf_light_t *l);
void pf_light_set_raw(pf_light_t *l, int raw);
void pf_light_set_night(pf_light_t *l, int night);
int pf_light_raw(const pf_light_t *l);
int pf_light_percent(const pf_light_t *l);

#endif
