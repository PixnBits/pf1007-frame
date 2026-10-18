#include "mt.h"

#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>

static void recount(pf_mt_state_t *s);

void pf_mt_init(pf_mt_state_t *s) {
    int i;
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->primary = -1;
    for (i = 0; i < PF_MT_SLOTS; i++) s->slot[i].id = -1;
}

static int do_ioctl(pf_ioctl_fn fn, int fd, unsigned long req, void *arg) {
    if (fn) return fn(fd, req, arg);
    return ioctl(fd, req, arg);
}

void pf_mt_seed(pf_mt_state_t *s, int fd, pf_ioctl_fn ioctl_fn) {
    struct input_absinfo info;
    int32_t slotv[1 + PF_MT_SLOTS];
    int have_x = 0, have_y = 0, have_id = 0;
    int have_mtx = 0, have_mty = 0;
    int i, cur;
    if (!s || fd < 0) return;
    cur = s->cur;
    if (cur < 0 || cur >= PF_MT_SLOTS) cur = 0;
    if (do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_MT_SLOT), &info) == 0 &&
        info.value >= 0 && info.value < PF_MT_SLOTS) {
        s->cur = (int)info.value;
        cur = s->cur;
    }
    slotv[0] = ABS_MT_POSITION_X;
    if (do_ioctl(ioctl_fn, fd, EVIOCGMTSLOTS(sizeof slotv), slotv) == 0) {
        have_x = 1;
        for (i = 0; i < PF_MT_SLOTS; i++) s->slot[i].x = (int)slotv[1 + i];
    }
    slotv[0] = ABS_MT_POSITION_Y;
    if (do_ioctl(ioctl_fn, fd, EVIOCGMTSLOTS(sizeof slotv), slotv) == 0) {
        have_y = 1;
        for (i = 0; i < PF_MT_SLOTS; i++) s->slot[i].y = (int)slotv[1 + i];
    }
    slotv[0] = ABS_MT_TRACKING_ID;
    if (do_ioctl(ioctl_fn, fd, EVIOCGMTSLOTS(sizeof slotv), slotv) == 0) {
        have_id = 1;
        for (i = 0; i < PF_MT_SLOTS; i++) {
            if (slotv[1 + i] >= 0) {
                s->slot[i].id = (int)slotv[1 + i];
                s->slot[i].active = 1;
            } else {
                s->slot[i].id = -1;
                s->slot[i].active = 0;
            }
        }
    }
    if (!have_x && do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_MT_POSITION_X), &info) == 0) {
        s->slot[cur].x = (int)info.value;
        have_mtx = 1;
    }
    if (!have_y && do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_MT_POSITION_Y), &info) == 0) {
        s->slot[cur].y = (int)info.value;
        have_mty = 1;
    }
    if (!have_x && !have_mtx &&
        do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_X), &info) == 0)
        s->slot[cur].x = (int)info.value;
    if (!have_y && !have_mty &&
        do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_Y), &info) == 0)
        s->slot[cur].y = (int)info.value;
    if (!have_id && do_ioctl(ioctl_fn, fd, EVIOCGABS(ABS_MT_TRACKING_ID), &info) == 0) {
        if (info.value >= 0) {
            s->slot[cur].id = (int)info.value;
            s->slot[cur].active = 1;
        } else {
            s->slot[cur].id = -1;
            s->slot[cur].active = 0;
        }
    }
    recount(s);
}

static void recount(pf_mt_state_t *s) {
    int i;
    s->n_down = 0;
    s->primary = -1;
    for (i = 0; i < PF_MT_SLOTS; i++) {
        if (!s->slot[i].active) continue;
        s->n_down++;
        if (s->primary < 0) s->primary = i;
    }
}

int pf_mt_feed(pf_mt_state_t *s, const struct input_event *ev, int n) {
    int i;
    int reports = 0;
    if (!s || !ev || n < 0) return 0;
    s->syn = 0;
    for (i = 0; i < n; i++) {
        const struct input_event *e = &ev[i];
        if (e->type == EV_ABS && e->code == ABS_MT_SLOT) {
            if (e->value >= 0 && e->value < PF_MT_SLOTS) s->cur = (int)e->value;
        } else if (e->type == EV_ABS && e->code == ABS_MT_TRACKING_ID) {
            int slot = s->cur;
            if (slot < 0 || slot >= PF_MT_SLOTS) continue;
            if (e->value < 0) {
                s->slot[slot].active = 0;
                s->slot[slot].id = -1;
            } else {
                s->slot[slot].id = (int)e->value;
                s->slot[slot].active = 1;
            }
        } else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_X) {
            if (s->cur >= 0 && s->cur < PF_MT_SLOTS) s->slot[s->cur].x = (int)e->value;
        } else if (e->type == EV_ABS && e->code == ABS_MT_POSITION_Y) {
            if (s->cur >= 0 && s->cur < PF_MT_SLOTS) s->slot[s->cur].y = (int)e->value;
        } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
            recount(s);
            s->syn = 1;
            reports++;
        }
    }
    return reports;
}

int pf_mt_edges(const pf_mt_state_t *prev, const pf_mt_state_t *cur,
                pf_mt_edge_t *out, int cap) {
    int i, n = 0;
    if (!prev || !cur || !out || cap < 1) return 0;
    for (i = 0; i < PF_MT_SLOTS; i++) {
        int was = prev->slot[i].active;
        int now = cur->slot[i].active;
        if (was && (!now || prev->slot[i].id != cur->slot[i].id)) {
            if (n < cap) {
                out[n].id = prev->slot[i].id;
                out[n].x = prev->slot[i].x;
                out[n].y = prev->slot[i].y;
                out[n].down = 0;
                n++;
            }
        }
        if (now && (!was || prev->slot[i].id != cur->slot[i].id)) {
            if (n < cap) {
                out[n].id = cur->slot[i].id;
                out[n].x = cur->slot[i].x;
                out[n].y = cur->slot[i].y;
                out[n].down = 1;
                n++;
            }
        } else if (was && now && prev->slot[i].id == cur->slot[i].id &&
                   (prev->slot[i].x != cur->slot[i].x || prev->slot[i].y != cur->slot[i].y)) {
            if (n < cap) {
                out[n].id = cur->slot[i].id;
                out[n].x = cur->slot[i].x;
                out[n].y = cur->slot[i].y;
                out[n].down = 1;
                n++;
            }
        }
    }
    return n;
}
