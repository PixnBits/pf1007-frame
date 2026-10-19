#ifndef PF_TOUCH_SVC_H
#define PF_TOUCH_SVC_H

#include "lvgl.h"

#include <stdint.h>

/* The frame's touch read. Tests feed the same fd path with a socketpair.
   Does not open a device node. */
void pf_touch_svc_init(lv_display_t *disp);
lv_indev_t *pf_touch_svc_indev(void);
/* 0 when the fd is still usable. -1 on ENODEV, EOF, or any other read error
   so the caller can close and reopen. EAGAIN and EINTR are not errors. */
int pf_touch_svc_fd(int fd, int64_t now_ms);
/* Seed both MT states from the touch fd the app already opened read-only.
   ioctl_fn NULL uses ioctl(2). Tests pass a shim. Does not open a device. */
void pf_touch_svc_seed(int fd, int (*ioctl_fn)(int fd, unsigned long req, void *arg));

#endif
