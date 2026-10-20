#ifndef PF_FRAME_WAIT_H
#define PF_FRAME_WAIT_H

#include <poll.h>
#include <stdint.h>

/* Arm a CLOCK_MONOTONIC timerfd. wait_ms of 0 or UINT32_MAX stores a zero
   it_value, so the timer is disarmed and cannot fire at once. */
void pf_arm_timerfd(int timerfd, uint32_t wait_ms);

/* The frame loop's wait. Negative fds are left out. Order is touch, power,
   timer, wake, watch, wpa. Arms the timerfd, then poll() with
   pf_poll_bound_ms. *np is how many slots were filled (at most 6).
   Returns poll()'s result, or 0 when nothing was armed to wait on.
   The caller still does the np==0 usleep; this function does not sleep. */
int pf_frame_wait(int touch, int power, int timerfd, int wake, int watch, int wpa,
                  uint32_t wait_ms, struct pollfd *fds, int fds_cap, int *np,
                  int *ix_touch, int *ix_power, int *ix_timer, int *ix_wake,
                  int *ix_watch, int *ix_wpa);

/* Same, plus the wpa monitor socket after wpa (skipped when mon == wpa or
   mon < 0). *np is at most 7. The frame loop uses this one. */
int pf_frame_wait_ex(int touch, int power, int timerfd, int wake, int watch, int wpa,
                     int mon, uint32_t wait_ms, struct pollfd *fds, int fds_cap, int *np,
                     int *ix_touch, int *ix_power, int *ix_timer, int *ix_wake,
                     int *ix_watch, int *ix_wpa, int *ix_mon);

#endif
