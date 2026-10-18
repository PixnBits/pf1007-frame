#ifndef PF_SHOT_H
#define PF_SHOT_H

#include "render.h"

/* Options shared by make screenshots and --screen.
   Night layout picture, built-in placeholder photos, touch marks.
   A non-empty directory replaces placeholder letters with that catalog.
   Screenshots paste DESIGN_DIR/placeholders/fit PNGs. The frame and the
   simulator still decode the prescaled placeholder JPEGs. */
void pf_shot_opts(pf_render_opts_t *opt, int night);
void pf_shot_use_dir(const char *dir);
/* Screenshot binary: load the six fitted PNGs. 0 on success.
   Missing PNGs print to stderr and return -1. Other builds return 0. */
int pf_shot_prepare(void);

#endif
