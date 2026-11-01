#define _POSIX_C_SOURCE 200809L
#include "input.h"

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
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

void pf_hook_layout_point(int x, int y, int portrait, int rot270, int hor, int *sx, int *sy) {
    if (!portrait && rot270) {
        pf_lvgl_rot270_pixel(x, y, hor, sx, sy);
        return;
    }
    if (sx) *sx = x;
    if (sy) *sy = y;
}

void pf_hook_layout_for_lv(int x, int y, int lv_rot, int hor, int ver, int *sx, int *sy) {
    int px = x;
    int py = y;
    /* Numeric values match lv_display_rotation_t. input.c does not include LVGL. */
    switch (lv_rot) {
    case 1: /* ROTATION_90: x' = ver - y - 1, y' = x. Inverse stores R180. */
        px = y;
        py = ver - 1 - x;
        break;
    case 2: /* ROTATION_180: x' = hor - x - 1, y' = ver - y - 1. */
        px = hor - 1 - x;
        py = ver - 1 - y;
        break;
    case 3: /* ROTATION_270: x' = y, y' = hor - x - 1. */
        px = hor - 1 - y;
        py = x;
        break;
    default:
        break;
    }
    if (sx) *sx = px;
    if (sy) *sy = py;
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
    int cx, cy;
};

static int slot_dist2(int x0, int y0, int x1, int y1) {
    int dx = x0 - x1;
    int dy = y0 - y1;
    return dx * dx + dy * dy;
}

/* move_px is pixels. The splash hold uses 100000 so travel does not cancel,
   and that square does not fit in a 32-bit int. */
static int64_t move_limit(const pf_hold_t *h) {
    return (int64_t)h->move_px * (int64_t)h->move_px;
}

static int count_down(const pf_hold_t *h) {
    int i, n = 0;
    for (i = 0; i < 4; i++) if (h->s[i].used && h->s[i].down) n++;
    return n;
}

static void begin_hold(pf_hold_t *h, int64_t t_ms) {
    int i, n = 0, sx = 0, sy = 0;
    h->active = 1;
    h->done = 0;
    h->cancel = 0;
    h->t0 = t_ms;
    for (i = 0; i < 4; i++) {
        if (!h->s[i].used || !h->s[i].down) continue;
        h->s[i].ox = h->s[i].x;
        h->s[i].oy = h->s[i].y;
        sx += h->s[i].x;
        sy += h->s[i].y;
        n++;
    }
    if (n) {
        h->cx = sx / n;
        h->cy = sy / n;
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
        int far = (int64_t)slot_dist2(h->s[found].x, h->s[found].y, x, y) > move_limit(h);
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
            if ((int64_t)slot_dist2(h->s[found].ox, h->s[found].oy, x, y) > move_limit(h)) {
                do_cancel(h);
                return PF_HOLD_CANCEL;
            }
        }
        return pf_hold_poll(h, t_ms);
    }

    /* A new tracking id within the drop window and 40 px continues that
       finger (SPEC §3.15). A far id while two contacts are still accounted
       for, including a ghost in the drop window, is a third finger.
       A lift older than the drop window is not a contact: reuse the slot.
       Leaving it used made the fifth finger a cancel for the rest of the run. */
    {
        int ghost = -1;
        int ghosts = 0;
        int64_t limit = move_limit(h);
        for (i = 0; i < 4; i++) {
            if (!h->s[i].used || h->s[i].down) continue;
            if (t_ms - h->s[i].last_ms > h->drop_ms) {
                h->s[i].used = 0;
                continue;
            }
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

float pf_hold_fraction(int64_t elapsed_ms, int64_t duration_ms) {
    double u;
    if (duration_ms <= 0) return 1.f;
    if (elapsed_ms <= 0) return 0.15f;
    u = (double)elapsed_ms / (double)duration_ms;
    if (u > 1) u = 1;
    return (float)(0.15 + 0.85 * u);
}

int pf_hold_fill_px(int w, int64_t elapsed_ms, int64_t duration_ms) {
    double u;
    double p;
    if (w <= 0) return 0;
    if (duration_ms <= 0) return w;
    if (elapsed_ms <= 0) p = 0.15;
    else {
        u = (double)elapsed_ms / (double)duration_ms;
        if (u > 1) u = 1;
        p = 0.15 + 0.85 * u;
    }
    return (int)lround((double)w * p);
}

float pf_hold_progress(const pf_hold_t *h, int64_t t_ms) {
    if (!h || !h->active || h->cancel) return 0.f;
    if (h->done) return 1.f;
    return pf_hold_fraction(t_ms - h->t0, h->duration_ms);
}

int pf_hold_is_active(const pf_hold_t *h) {
    return h && h->active && !h->cancel && !h->done;
}

void pf_hold_centroid(const pf_hold_t *h, int *x, int *y) {
    if (x) *x = h ? h->cx : 0;
    if (y) *y = h ? h->cy : 0;
}

int64_t pf_hold_t0(const pf_hold_t *h) {
    return h ? h->t0 : 0;
}

int pf_hold_panel_x(int screen_w) {
    return (screen_w - 600) / 2;
}

int pf_hold_panel_y(int centroid_y, int screen_h) {
    if (centroid_y >= screen_h / 2) return 24;
    return screen_h - 24 - 152;
}

struct pf_btn_hold {
    int down;
    int tracking;
    int fired;
    int64_t t0;
    int64_t t_lift;
    int rx, ry, rw, rh;
    int duration_ms;
};

static int btn_outside(const pf_btn_hold_t *b, int x, int y) {
    long dx = 0;
    long dy = 0;
    if (x < b->rx) dx = (long)b->rx - x;
    else if (x >= b->rx + b->rw) dx = (long)x - (b->rx + b->rw);
    if (y < b->ry) dy = (long)b->ry - y;
    else if (y >= b->ry + b->rh) dy = (long)y - (b->ry + b->rh);
    return dx * dx + dy * dy > 24L * 24L;
}

static pf_btn_state_t btn_finish_drop(pf_btn_hold_t *b) {
    int64_t held = b->t_lift - b->t0;
    b->tracking = 0;
    b->down = 0;
    if (held >= 0 && held < 500) return PF_BTN_SHORT;
    return PF_BTN_CANCEL;
}

pf_btn_hold_t *pf_btn_hold_new(int duration_ms) {
    pf_btn_hold_t *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->duration_ms = duration_ms > 0 ? duration_ms : 1;
    b->t_lift = -1;
    return b;
}

void pf_btn_hold_free(pf_btn_hold_t *b) { free(b); }

void pf_btn_hold_set_ms(pf_btn_hold_t *b, int duration_ms) {
    if (!b || b->tracking) return;
    b->duration_ms = duration_ms > 0 ? duration_ms : 1;
}

int pf_btn_hold_active(const pf_btn_hold_t *b) {
    return b && b->tracking;
}

void pf_btn_hold_reset(pf_btn_hold_t *b) {
    int dur;
    if (!b) return;
    dur = b->duration_ms;
    memset(b, 0, sizeof *b);
    b->duration_ms = dur;
    b->t_lift = -1;
}

pf_btn_state_t pf_btn_hold_poll(pf_btn_hold_t *b, int64_t t_ms) {
    if (!b || !b->tracking) return PF_BTN_IDLE;
    if (b->fired) return PF_BTN_DONE;
    if (!b->down && b->t_lift >= 0 && t_ms - b->t_lift > 150) return btn_finish_drop(b);
    if (t_ms - b->t0 >= b->duration_ms) {
        b->fired = 1;
        return PF_BTN_FIRED;
    }
    return PF_BTN_ACTIVE;
}

pf_btn_state_t pf_btn_hold_down(pf_btn_hold_t *b, int64_t t_ms, int x, int y,
                                int rx, int ry, int rw, int rh) {
    if (!b) return PF_BTN_IDLE;
    if (b->tracking && !b->down) {
        if (btn_outside(b, x, y)) {
            b->tracking = 0;
            b->down = 0;
            return PF_BTN_CANCEL;
        }
        if (t_ms - b->t_lift > 150) return btn_finish_drop(b);
        b->down = 1;
        b->t_lift = -1;
        return pf_btn_hold_poll(b, t_ms);
    }
    if (b->tracking && b->down) {
        if (btn_outside(b, x, y)) {
            b->tracking = 0;
            b->down = 0;
            return PF_BTN_CANCEL;
        }
        return pf_btn_hold_poll(b, t_ms);
    }
    b->tracking = 1;
    b->down = 1;
    b->fired = 0;
    b->t0 = t_ms;
    b->t_lift = -1;
    b->rx = rx;
    b->ry = ry;
    b->rw = rw;
    b->rh = rh;
    return PF_BTN_ACTIVE;
}

pf_btn_state_t pf_btn_hold_move(pf_btn_hold_t *b, int64_t t_ms, int x, int y) {
    if (!b || !b->tracking || !b->down) return b && b->tracking ? PF_BTN_ACTIVE : PF_BTN_IDLE;
    if (btn_outside(b, x, y)) {
        b->tracking = 0;
        b->down = 0;
        return PF_BTN_CANCEL;
    }
    return pf_btn_hold_poll(b, t_ms);
}

pf_btn_state_t pf_btn_hold_up(pf_btn_hold_t *b, int64_t t_ms) {
    if (!b || !b->tracking || !b->down) return PF_BTN_IDLE;
    if (!b->fired && t_ms - b->t0 >= b->duration_ms) {
        b->fired = 1;
        b->down = 0;
        b->t_lift = t_ms;
        return PF_BTN_FIRED;
    }
    b->down = 0;
    b->t_lift = t_ms;
    if (b->fired) return PF_BTN_DONE;
    return PF_BTN_ACTIVE;
}

int pf_btn_hold_fill_px(const pf_btn_hold_t *b, int64_t t_ms) {
    if (!b || !b->tracking) return 0;
    return pf_hold_fill_px(b->rw, t_ms - b->t0, b->duration_ms);
}

int pf_btn_hold_permille(const pf_btn_hold_t *b, int64_t t_ms) {
    if (!b || !b->tracking) return 0;
    return pf_hold_fill_px(1000, t_ms - b->t0, b->duration_ms);
}

uint32_t pf_poll_bound_ms(uint32_t wait_ms) {
    if (wait_ms > (uint32_t)PF_POLL_CAP_MS) return (uint32_t)PF_POLL_CAP_MS;
    return wait_ms;
}

uint32_t pf_loop_wait_ms(uint32_t lv_next_ms, uint32_t extra_ms) {
    if (lv_next_ms == 0 || extra_ms == 0) return 0;
    if (lv_next_ms == UINT32_MAX) return extra_ms;
    if (extra_ms == UINT32_MAX) return lv_next_ms;
    return lv_next_ms < extra_ms ? lv_next_ms : extra_ms;
}

uint32_t pf_power_next_ms(const pf_power_t *p, int64_t now_ms) {
    int64_t due;
    if (!p || !p->down || p->long_fired) return UINT32_MAX;
    due = p->t_down + 1500;
    if (due <= now_ms) return 0;
    if (due - now_ms > (int64_t)UINT32_MAX) return UINT32_MAX;
    return (uint32_t)(due - now_ms);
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
    /* The hold already crossed 1500 ms. A late read must not swallow it. */
    p->long_fired = 1;
    return PF_PWR_LONG;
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
