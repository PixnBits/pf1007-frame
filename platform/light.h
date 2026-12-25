#ifndef PF_LIGHT_H
#define PF_LIGHT_H

#include <stdint.h>

/* Ambient light for Auto brightness.
   Host, sim, screenshots, and tests use pf_light_fake. The frame binary
   uses pf_light_sysfs. The root is the sysfs root (NULL is /sys). The
   reader scans <root>/bus/iio/devices/iio:device<N>/name for exactly
   pf1007-lradc-light and reads in_voltage0_raw. It never opens a fixed
   index. The open is O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK on the final
   file, so a symlink name or value is rejected and a fifo cannot stall the
   pump. A directory symlink at iio:deviceN is the normal sysfs layout and
   is followed. A value outside 0..63, or any non-integer, is no reading.

   Day curve (monotonic, integer division). Saturation is raw 57, the
   flashlight reading that pegged the channel. Raw 57..63 are 100%.
     below 57: 10 + raw * 90 / 57
     raw 0     -> 10%    backlight level 1 of 10
     raw >= 57 -> 100%   backlight level 10 of 10
   On a 10-step backlight, level is (percent * 10) / 100, and 100% is 10.
   Night clamp, unchanged: min(day, 35%) and at least 8%. A dark reading
   stays near 10% at night until the day curve passes 35%.
   No reading, unchanged: 35% at night, 80% by day.
   pf_light_percent is that instant map of the last raw value. It does
   not smooth.

   pf_light_sample(now_ms) reads at most once per 1000 ms of the caller
   clock. It keeps the last 5 good samples, takes their median, then an
   EMA (one quarter of the step) on that raw value, then the curve.
   The published percent moves only when the curve result differs by
   4 points or more. One failed read leaves the published percent.
   Five failed reads in a row drop the window and publish the no-reading
   percent. Night changes apply the clamp to the current smoothed raw
   immediately. They do not wait for the EMA.

   Brightness pref, pf_light_level_percent:
     0 Auto, and any other value: the sensor percent
     1 Low:    40%
     2 Medium: 70%
     3 High:   90%
   Fixed levels ignore the sensor and the night clamp. */

typedef struct pf_light pf_light_t;

pf_light_t *pf_light_fake(void);
pf_light_t *pf_light_sysfs(const char *root);
void pf_light_free(pf_light_t *l);
void pf_light_set_raw(pf_light_t *l, int raw);
void pf_light_set_night(pf_light_t *l, int night);
int pf_light_raw(const pf_light_t *l);
int pf_light_percent(const pf_light_t *l);
/* One read. 0..63, or -1. The fake returns the injected raw. */
int pf_light_read(pf_light_t *l);
/* Smoothed percent at now_ms. -1 when l is NULL. */
int pf_light_sample(pf_light_t *l, int64_t now_ms);
int pf_light_output(const pf_light_t *l);
int pf_light_level_percent(int brightness, int sensor_pct);

#endif
