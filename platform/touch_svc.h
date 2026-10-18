#ifndef PF_TOUCH_SVC_H
#define PF_TOUCH_SVC_H

#include "lvgl.h"

#include <stdint.h>

/* The frame's touch read. Tests feed the same fd path with a socketpair.
   Does not open a device node. */
void pf_touch_svc_init(lv_display_t *disp);
lv_indev_t *pf_touch_svc_indev(void);
void pf_touch_svc_fd(int fd, int64_t now_ms);

#endif
