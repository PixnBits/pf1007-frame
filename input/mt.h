#ifndef PF_MT_H
#define PF_MT_H

#include <linux/input.h>

/* silead_ts ABS_MT protocol B, up to 4 slots. Pure over struct input_event:
   the reader uses the struct fields, not byte offsets (armhf timeval differs). */

enum { PF_MT_SLOTS = 4 };

typedef struct {
    int id;
    int x, y;
    int active;
} pf_mt_slot_t;

typedef struct {
    int cur;
    pf_mt_slot_t slot[PF_MT_SLOTS];
    int n_down;
    int primary;
    int syn;
} pf_mt_state_t;

typedef struct {
    int id;
    int x, y;
    int down;
} pf_mt_edge_t;

void pf_mt_init(pf_mt_state_t *s);

/* Read-only seed of the kernel's current MT values. ioctl_fn NULL calls
   ioctl(2) on fd. Tests pass a shim and never open a device node.
   EVIOCGMTSLOTS fills every slot. EVIOCGABS fills the current slot when
   the per-slot read is missing, and ABS_X/ABS_Y fill a missing MT position.
   A position alone does not mark a slot down. Tracking id < 0 stays up,
   with x and y remembered so a later event that omits one axis keeps it. */
typedef int (*pf_ioctl_fn)(int fd, unsigned long req, void *arg);
void pf_mt_seed(pf_mt_state_t *s, int fd, pf_ioctl_fn ioctl_fn);

/* Returns how many SYN_REPORT events were in the array. */
int pf_mt_feed(pf_mt_state_t *s, const struct input_event *ev, int n);

/* Up then down when a slot's tracking id changes. Moves are down=1. */
int pf_mt_edges(const pf_mt_state_t *prev, const pf_mt_state_t *cur,
                pf_mt_edge_t *out, int cap);

#endif
