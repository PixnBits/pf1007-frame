#ifndef PF_THEME_H
#define PF_THEME_H

#include <stdint.h>

void pf_theme_set(int night);
int pf_theme_is_night(void);
uint32_t pf_theme_color(int id);

#endif
