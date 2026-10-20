#include "frame_wait.h"

#include "input.h"

#include <string.h>
#include <time.h>

#include <sys/timerfd.h>

void pf_arm_timerfd(int timerfd, uint32_t wait_ms) {
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    if (timerfd < 0) return;
    /* 0 and "no deadline" both disarm. A zero it_value must not be left armed. */
    if (wait_ms > 0 && wait_ms != UINT32_MAX) {
        its.it_value.tv_sec = (time_t)(wait_ms / 1000u);
        its.it_value.tv_nsec = (long)(wait_ms % 1000u) * 1000000L;
    }
    timerfd_settime(timerfd, 0, &its, NULL);
}

static int add_fd(struct pollfd *fds, int cap, int *np, int fd) {
    int ix;
    if (fd < 0) return -1;
    ix = *np;
    if (ix >= cap) return -1;
    fds[ix].fd = fd;
    fds[ix].events = POLLIN;
    fds[ix].revents = 0;
    *np = ix + 1;
    return ix;
}

int pf_frame_wait_ex(int touch, int power, int timerfd, int wake, int watch, int wpa,
                     int mon, uint32_t wait_ms, struct pollfd *fds, int fds_cap, int *np,
                     int *ix_touch, int *ix_power, int *ix_timer, int *ix_wake,
                     int *ix_watch, int *ix_wpa, int *ix_mon) {
    int n = 0;
    if (!fds || !np || fds_cap < 1) return -1;
    if (ix_touch) *ix_touch = -1;
    if (ix_power) *ix_power = -1;
    if (ix_timer) *ix_timer = -1;
    if (ix_wake) *ix_wake = -1;
    if (ix_watch) *ix_watch = -1;
    if (ix_wpa) *ix_wpa = -1;
    if (ix_mon) *ix_mon = -1;
    pf_arm_timerfd(timerfd, wait_ms);
    if (ix_touch) *ix_touch = add_fd(fds, fds_cap, &n, touch);
    if (ix_power) *ix_power = add_fd(fds, fds_cap, &n, power);
    if (ix_timer) *ix_timer = add_fd(fds, fds_cap, &n, timerfd);
    if (ix_wake) *ix_wake = add_fd(fds, fds_cap, &n, wake);
    if (ix_watch) *ix_watch = add_fd(fds, fds_cap, &n, watch);
    if (ix_wpa) *ix_wpa = add_fd(fds, fds_cap, &n, wpa);
    /* Monitor socket (wpa events). Left out when it is the command socket. */
    if (ix_mon && mon != wpa) *ix_mon = add_fd(fds, fds_cap, &n, mon);
    *np = n;
    if (n == 0) return 0;
    return poll(fds, (nfds_t)n, (int)pf_poll_bound_ms(wait_ms));
}

int pf_frame_wait(int touch, int power, int timerfd, int wake, int watch, int wpa,
                  uint32_t wait_ms, struct pollfd *fds, int fds_cap, int *np,
                  int *ix_touch, int *ix_power, int *ix_timer, int *ix_wake,
                  int *ix_watch, int *ix_wpa) {
    return pf_frame_wait_ex(touch, power, timerfd, wake, watch, wpa, -1, wait_ms, fds,
                            fds_cap, np, ix_touch, ix_power, ix_timer, ix_wake,
                            ix_watch, ix_wpa, NULL);
}
