#include "light.h"

#include <stdlib.h>

struct pf_light {
    int raw;
    int night;
};

pf_light_t *pf_light_fake(void) {
    pf_light_t *l = (pf_light_t *)calloc(1, sizeof *l);
    if (!l) return NULL;
    l->raw = -1;
    l->night = 1;
    return l;
}

void pf_light_free(pf_light_t *l) { free(l); }

void pf_light_set_raw(pf_light_t *l, int raw) {
    if (l) l->raw = raw;
}

void pf_light_set_night(pf_light_t *l, int night) {
    if (l) l->night = night ? 1 : 0;
}

int pf_light_raw(const pf_light_t *l) { return l ? l->raw : -1; }

static int day_curve(int raw) {
    if (raw <= 26) return 50;
    if (raw >= 60) return 100;
    return 50 + (raw - 26) * 50 / 34;
}

int pf_light_percent(const pf_light_t *l) {
    int p;
    if (!l) return -1;
    if (l->raw < 0) return l->night ? 35 : 80;
    p = day_curve(l->raw);
    if (l->night) {
        if (p > 35) p = 35;
        if (p < 8) p = 8;
    }
    return p;
}
