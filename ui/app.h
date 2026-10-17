#ifndef PF_APP_H
#define PF_APP_H

#include "mt.h"

#include <stdint.h>

/* Landscape first-boot flow. Screenshots do not use this. */
void pf_app_init(const char *config_dir);
void pf_app_render(void);
/* Call from the main loop. Redraws when an input asked for it. */
void pf_app_idle(void);
/* action: 1 short press, 2 long press (SPEC §13.1). */
void pf_app_power(int action);

struct pf_backlight;
void pf_app_set_backlight(struct pf_backlight *b);

/* One SYN_REPORT. edges are contact changes since the previous report.
   lx/ly are the primary contact in logical pixels. */
void pf_app_mt_frame(int64_t t_ms, const pf_mt_edge_t *edges, int nedges,
                     int n_down, int primary_down, int lx, int ly);

#endif
