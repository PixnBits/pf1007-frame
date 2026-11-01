#include "touch_svc.h"

#include "app.h"
#include "input.h"
#include "mt.h"
#include "trace.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <linux/input.h>

static lv_indev_t *g_touch;
static pf_mt_state_t g_mt, g_mt_prev;
static int g_px, g_py, g_pressed;
static int g_lx, g_ly;

static void pointer_read(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = g_px;
    data->point.y = g_py;
    data->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* Panel pixels. LVGL rotates them with the display. The gesture map is separate. */
static void map_panel(int rx, int ry, int *px, int *py) {
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    if (rx > 639) rx = 639;
    if (ry > 959) ry = 959;
    pf_touch_raw_to_panel(rx, ry, px, py);
    if (*px > 799) *px = 799;
    if (*py > 1279) *py = 1279;
}

static void logical_from_raw(int rx, int ry, int *lx, int *ly) {
    int r = pf_app_touch_rot();
    pf_rot_t rot = (r >= PF_ROT_R0 && r <= PF_ROT_R270) ? (pf_rot_t)r : PF_ROT_R0;
    pf_touch_raw_to_logical(rot, rx, ry, lx, ly);
}

void pf_touch_svc_init(lv_display_t *disp) {
    lv_indev_t *touch;
    pf_mt_init(&g_mt);
    pf_mt_init(&g_mt_prev);
    g_px = g_py = g_pressed = 0;
    g_lx = g_ly = 0;
    touch = lv_indev_create();
    if (!touch) {
        g_touch = NULL;
        return;
    }
    lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch, pointer_read);
    lv_indev_set_display(touch, disp);
    /* TIMER mode runs the pointer every LV_DEF_REFR_PERIOD (33 ms) and
       wakes the frame between slideshow changes. EVENT mode stays paused
       until a touch read, then only while a finger is down. */
    lv_indev_set_mode(touch, LV_INDEV_MODE_EVENT);
    g_touch = touch;
}

lv_indev_t *pf_touch_svc_indev(void) { return g_touch; }

void pf_touch_svc_seed(int fd, int (*ioctl_fn)(int fd, unsigned long req, void *arg)) {
    pf_mt_seed(&g_mt, fd, ioctl_fn);
    pf_mt_seed(&g_mt_prev, fd, ioctl_fn);
}

/* Down and up only. Moves stay out of the trace. Slot is the MT index. */
static void trace_slot_edges(void) {
    int i;
    for (i = 0; i < PF_MT_SLOTS; i++) {
        int was = g_mt_prev.slot[i].active;
        int now = g_mt.slot[i].active;
        int changed = g_mt_prev.slot[i].id != g_mt.slot[i].id;
        if (was && (!now || changed)) {
            int lx, ly;
            logical_from_raw(g_mt_prev.slot[i].x, g_mt_prev.slot[i].y, &lx, &ly);
            pf_trace_touch(0, i, g_mt_prev.slot[i].x, g_mt_prev.slot[i].y, lx, ly);
        }
        if (now && (!was || changed)) {
            int lx, ly;
            logical_from_raw(g_mt.slot[i].x, g_mt.slot[i].y, &lx, &ly);
            pf_trace_touch(1, i, g_mt.slot[i].x, g_mt.slot[i].y, lx, ly);
        }
    }
}

int pf_touch_svc_fd(int fd, int64_t now_ms) {
    struct input_event ev;
    int bad = 0;
    if (fd < 0) return -1;
    /* A tap in the same wake as the completing inotify must see the photo. */
    pf_app_sync_library();
    for (;;) {
        ssize_t n = read(fd, &ev, sizeof ev);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n != (ssize_t)sizeof ev) {
            bad = 1;
            break;
        }
        if (!pf_mt_feed(&g_mt, &ev, 1)) continue;
        {
            pf_mt_edge_t edges[8];
            int n;
            int i;
            PF_TRACE(trace_slot_edges());
            n = pf_mt_edges(&g_mt_prev, &g_mt, edges, 8);
            g_mt_prev = g_mt;
            for (i = 0; i < n; i++) {
                int x, y;
                logical_from_raw(edges[i].x, edges[i].y, &x, &y);
                edges[i].x = x;
                edges[i].y = y;
            }
            g_pressed = 0;
            if (g_mt.primary >= 0) {
                int rx = g_mt.slot[g_mt.primary].x;
                int ry = g_mt.slot[g_mt.primary].y;
                map_panel(rx, ry, &g_px, &g_py);
                g_pressed = 1;
                /* Keep this across the lift. The up frame has no primary,
                   and a local (0,0) made a left tap look like neither a
                   tap nor a swipe. */
                logical_from_raw(rx, ry, &g_lx, &g_ly);
            }
            pf_app_mt_frame(now_ms, edges, n, g_mt.n_down, g_pressed, g_lx, g_ly);
        }
    }
    /* The hold that opened Settings is still down. A click here would hit
       whatever row is under those fingers. */
    if (pf_app_consume_pointer()) g_pressed = 0;
    /* Gestures use the evdev edges above. This read is only so a press
       reaches LVGL widgets without a 33 ms poll. */
    if (g_touch) lv_indev_read(g_touch);
    return bad ? -1 : 0;
}
