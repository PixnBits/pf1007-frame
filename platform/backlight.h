#ifndef PF_BACKLIGHT_H
#define PF_BACKLIGHT_H

/* set_level / get_level use the sysfs brightness range (max is 10 on the frame).
   blank writes bl_power = 4 and leaves brightness alone. unblank writes 0.
   Tests pass a temp directory. NULL base means /sys/class/backlight/backlight
   and is only for the frame process. */

typedef struct pf_backlight pf_backlight_t;

pf_backlight_t *pf_backlight_fake(int max_brightness);
pf_backlight_t *pf_backlight_sysfs(const char *base);
void pf_backlight_free(pf_backlight_t *b);

int pf_backlight_max(const pf_backlight_t *b);
/* Percent is round(percent / 100 * max), then clamped to the cap.
   The cap starts at 100. set_level stays in sysfs units and also clamps. */
void pf_backlight_set_cap_percent(pf_backlight_t *b, int percent);
int pf_backlight_cap_percent(const pf_backlight_t *b);
int pf_backlight_set_percent(pf_backlight_t *b, int percent);
int pf_backlight_set_level(pf_backlight_t *b, int level);
int pf_backlight_get_level(pf_backlight_t *b);
int pf_backlight_blank(pf_backlight_t *b);
int pf_backlight_unblank(pf_backlight_t *b);
int pf_backlight_power(const pf_backlight_t *b);

#endif
