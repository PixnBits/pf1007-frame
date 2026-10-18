#ifndef PF_SHOT_H
#define PF_SHOT_H

#include "render.h"

/* Options shared by make screenshots and --screen.
   Night layout picture, built-in placeholder photos, touch marks.
   A non-empty directory replaces placeholder letters with that catalog. */
void pf_shot_opts(pf_render_opts_t *opt, int night);
void pf_shot_use_dir(const char *dir);

#endif
