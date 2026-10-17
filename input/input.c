#define _POSIX_C_SOURCE 200809L
#include "input.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/input.h>
#endif

void pf_touch_raw_to_panel(int tx, int ty, int *px, int *py) {
    if (px) *px = tx * 800 / 640;
    if (py) *py = ty * 1280 / 960;
}

void pf_panel_to_logical(pf_rot_t rot, int px, int py, int *lx, int *ly) {
    int x = px;
    int y = py;
    switch (rot) {
    case PF_ROT_R0:
        x = py;
        y = 799 - px;
        break;
    case PF_ROT_R90:
        break;
    case PF_ROT_R180:
        x = 1279 - py;
        y = px;
        break;
    case PF_ROT_R270:
        x = 799 - px;
        y = 1279 - py;
        break;
    }
    if (lx) *lx = x;
    if (ly) *ly = y;
}

void pf_touch_raw_to_logical(pf_rot_t rot, int tx, int ty, int *lx, int *ly) {
    int px, py;
    pf_touch_raw_to_panel(tx, ty, &px, &py);
    pf_panel_to_logical(rot, px, py, lx, ly);
}

void pf_lvgl_rot270_pixel(int lx, int ly, int logical_h, int *px, int *py) {
    /* lv_draw_sw rotate270: dest_x = src_h - ly - 1, dest_y = lx. */
    if (px) *px = logical_h - ly - 1;
    if (py) *py = lx;
}

void pf_lvgl_rot270_point(int px, int py, int hor_res, int *lx, int *ly) {
    /* lv_display_rotate_point(ROTATION_270): x' = y, y' = hor_res - x - 1. */
    if (lx) *lx = py;
    if (ly) *ly = hor_res - px - 1;
}

const char *pf_input_match_name(const pf_named_dev_t *devs, int n, const char *want) {
    int i;
    if (!devs || !want) return NULL;
    for (i = 0; i < n; i++) {
        if (devs[i].name && strcmp(devs[i].name, want) == 0) return devs[i].path;
    }
    return NULL;
}

static int event_node(const char *name) {
    const char *p;
    if (!name || strncmp(name, "event", 5) != 0) return 0;
    p = name + 5;
    if (!*p) return 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    return 1;
}

int pf_input_scan_dir(const char *dir, const char *want,
                      int (*read_name)(const char *path, char *buf, size_t n, void *ud),
                      void *ud, char *out_path, size_t out_n) {
    DIR *d;
    struct dirent *de;
    if (!dir || !want || !read_name || !out_path || out_n == 0) return -1;
    d = opendir(dir);
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        char name[256];
        if (!event_node(de->d_name)) continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        name[0] = 0;
        if (read_name(path, name, sizeof name, ud) != 0) continue;
        if (strcmp(name, want) != 0) continue;
        snprintf(out_path, out_n, "%s", path);
        closedir(d);
        return 0;
    }
    closedir(d);
    return -1;
}

int pf_evdev_read_name(const char *path, char *buf, size_t n, void *ud) {
    int fd;
    (void)ud;
    if (!path || !buf || n == 0) return -1;
    buf[0] = 0;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
#ifdef EVIOCGNAME
    if (ioctl(fd, EVIOCGNAME(n), buf) < 0) {
        close(fd);
        buf[0] = 0;
        return -1;
    }
#else
    close(fd);
    return -1;
#endif
    close(fd);
    buf[n - 1] = 0;
    return 0;
}

typedef struct {
    int used;
    int id;
    int x, y;
    int down;
    int64_t last_ms;
    int ox, oy;
} pf_hold_slot_t;

struct pf_hold {
    int duration_ms;
    int drop_ms;
    int move_px;
    pf_hold_slot_t s[4];
    int active;
    int done;
    int cancel;
    int64_t t0;
};

static int slot_dist2(int x0, int y0, int x1, int y1) {
    int dx = x0 - x1;
    int dy = y0 - y1;
    return dx * dx + dy * dy;
}

static int count_down(const pf_hold_t *h) {
    int i, n = 0;
    for (i = 0; i < 4; i++) if (h->s[i].used && h->s[i].down) n++;
    return n;
}

static void begin_hold(pf_hold_t *h, int64_t t_ms) {
    int i;
    h->active = 1;
    h->done = 0;
    h->cancel = 0;
    h->t0 = t_ms;
    for (i = 0; i < 4; i++) {
        if (!h->s[i].used || !h->s[i].down) continue;
        h->s[i].ox = h->s[i].x;
        h->s[i].oy = h->s[i].y;
    }
}

static pf_hold_state_t finish_state(pf_hold_t *h) {
    if (h->cancel) return PF_HOLD_CANCEL;
    if (h->done) return PF_HOLD_DONE;
    if (h->active) return PF_HOLD_ACTIVE;
    return PF_HOLD_IDLE;
}

pf_hold_t *pf_hold_new(int duration_ms, int drop_ms, int move_px) {
    pf_hold_t *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->duration_ms = duration_ms > 0 ? duration_ms : 1;
    h->drop_ms = drop_ms;
    h->move_px = move_px;
    return h;
}

void pf_hold_free(pf_hold_t *h) { free(h); }

void pf_hold_reset(pf_hold_t *h) {
    int dur, drop, move;
    if (!h) return;
    dur = h->duration_ms;
    drop = h->drop_ms;
    move = h->move_px;
    memset(h, 0, sizeof *h);
    h->duration_ms = dur;
    h->drop_ms = drop;
    h->move_px = move;
}

static void do_cancel(pf_hold_t *h) {
    h->cancel = 1;
    h->active = 0;
    h->done = 0;
}

pf_hold_state_t pf_hold_poll(pf_hold_t *h, int64_t t_ms) {
    int i, present = 0;
    if (!h) return PF_HOLD_IDLE;
    if (h->cancel) return PF_HOLD_CANCEL;
    if (h->done) return PF_HOLD_DONE;
    if (!h->active) return PF_HOLD_IDLE;
    for (i = 0; i < 4; i++) {
        if (!h->s[i].used) continue;
        if (h->s[i].down) present++;
        else if (t_ms - h->s[i].last_ms <= h->drop_ms) present++;
    }
    if (present < 2) {
        do_cancel(h);
        return PF_HOLD_CANCEL;
    }
    if (t_ms - h->t0 >= h->duration_ms) {
        h->done = 1;
        return PF_HOLD_DONE;
    }
    return PF_HOLD_ACTIVE;
}

pf_hold_state_t pf_hold_event(pf_hold_t *h, int64_t t_ms, int id, int x, int y, int down) {
    int i, found = -1;
    int limit;
    if (!h) return PF_HOLD_IDLE;
    if (h->cancel) return PF_HOLD_CANCEL;
    if (h->done) return PF_HOLD_DONE;

    for (i = 0; i < 4; i++) {
        if (h->s[i].used && h->s[i].id == id) { found = i; break; }
    }

    if (!down) {
        if (found >= 0) {
            h->s[found].down = 0;
            h->s[found].last_ms = t_ms;
            h->s[found].x = x;
            h->s[found].y = y;
        }
        return pf_hold_poll(h, t_ms);
    }

    if (found >= 0 && !h->s[found].down) {
        int late = (t_ms - h->s[found].last_ms) > h->drop_ms;
        int far = slot_dist2(h->s[found].x, h->s[found].y, x, y) > h->move_px * h->move_px;
        if (h->active && (late || far)) {
            do_cancel(h);
            return PF_HOLD_CANCEL;
        }
        h->s[found].down = 1;
        h->s[found].x = x;
        h->s[found].y = y;
        h->s[found].last_ms = t_ms;
        return pf_hold_poll(h, t_ms);
    }

    if (found >= 0 && h->s[found].down) {
        h->s[found].x = x;
        h->s[found].y = y;
        h->s[found].last_ms = t_ms;
        if (h->active) {
            limit = h->move_px * h->move_px;
            if (slot_dist2(h->s[found].ox, h->s[found].oy, x, y) > limit) {
                do_cancel(h);
                return PF_HOLD_CANCEL;
            }
        }
        return pf_hold_poll(h, t_ms);
    }

    /* A new tracking id within the drop window and 40 px continues that
       finger (SPEC §3.15). A far id while two contacts are still accounted
       for, including a ghost in the drop window, is a third finger. */
    {
        int ghost = -1;
        int ghosts = 0;
        int limit = h->move_px * h->move_px;
        for (i = 0; i < 4; i++) {
            if (!h->s[i].used || h->s[i].down) continue;
            if (t_ms - h->s[i].last_ms > h->drop_ms) continue;
            ghosts++;
            if (slot_dist2(h->s[i].x, h->s[i].y, x, y) <= limit) ghost = i;
        }
        if (ghost >= 0) {
            h->s[ghost].id = id;
            h->s[ghost].down = 1;
            h->s[ghost].x = x;
            h->s[ghost].y = y;
            h->s[ghost].last_ms = t_ms;
            return pf_hold_poll(h, t_ms);
        }
        if (count_down(h) + ghosts >= 2) {
            do_cancel(h);
            return PF_HOLD_CANCEL;
        }
    }
    if (count_down(h) >= 2) {
        do_cancel(h);
        return PF_HOLD_CANCEL;
    }
    for (i = 0; i < 4; i++) if (!h->s[i].used) { found = i; break; }
    if (found < 0) {
        do_cancel(h);
        return PF_HOLD_CANCEL;
    }
    h->s[found].used = 1;
    h->s[found].id = id;
    h->s[found].x = x;
    h->s[found].y = y;
    h->s[found].down = 1;
    h->s[found].last_ms = t_ms;
    h->s[found].ox = x;
    h->s[found].oy = y;
    if (!h->active && count_down(h) >= 2) begin_hold(h, t_ms);
    return finish_state(h);
}

float pf_hold_progress(const pf_hold_t *h, int64_t t_ms) {
    double u;
    if (!h || !h->active || h->cancel) return 0.f;
    if (h->done) return 1.f;
    if (t_ms <= h->t0) return 0.15f;
    u = (double)(t_ms - h->t0) / (double)h->duration_ms;
    if (u < 0) u = 0;
    if (u > 1) u = 1;
    return (float)(0.15 + 0.85 * u);
}

void pf_power_init(pf_power_t *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
}

static pf_pwr_action_t classify_release(pf_power_t *p, int64_t t_ms) {
    int64_t dt = t_ms - p->t_down;
    p->down = 0;
    if (p->long_fired) return PF_PWR_NONE;
    if (dt < 1000) return PF_PWR_SHORT;
    if (dt < 1500) return PF_PWR_DEAD;
    return PF_PWR_NONE;
}

pf_pwr_action_t pf_power_tick(pf_power_t *p, int64_t t_ms) {
    if (!p || !p->down || p->long_fired) return PF_PWR_NONE;
    if (t_ms - p->t_down >= 1500) {
        p->long_fired = 1;
        return PF_PWR_LONG;
    }
    return PF_PWR_NONE;
}

pf_pwr_action_t pf_power_event(pf_power_t *p, int64_t t_ms, int down) {
    if (!p) return PF_PWR_NONE;
    if (down && !p->down) {
        p->down = 1;
        p->long_fired = 0;
        p->t_down = t_ms;
        return PF_PWR_NONE;
    }
    if (down && p->down) return pf_power_tick(p, t_ms);
    if (!down && p->down) return classify_release(p, t_ms);
    return PF_PWR_NONE;
}
