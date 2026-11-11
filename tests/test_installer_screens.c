#include "screens.h"
#include "screens_copy.h"
#include "pngwrite.h"
#include "theme.h"
#include "layout_gen.h"

#include "lvgl.h"

#include <errno.h>
#include <ftw.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint8_t *g_px;
static int g_stride;
static lv_display_t *g_disp;
static int g_w, g_h;
static int g_hard_fail;
static int g_pass_n;
static int g_keep_dir;
static uint32_t g_fake_ms;
static lv_point_t g_ptr;
static int g_ptr_down;
static lv_indev_t *g_in;
static const char *g_err_code;
static long g_us_consent2;
static long g_us_error_max;

/* One full label equals one of these. Tags are gone, so the old
 * "SCREEN <id>" count is not the check. */
static const char *const k_titles[] = {
    "Backing up your frame",
    "Installation stopped",
    "Backup complete",
    "Install PF1007?",
    "Install now?",
    "Nothing was changed",
    "Install isn\u2019t ready yet",
    "PF1007 is installed",
};

static const char *const k_tokens[] = {
    "SCREEN", "BUTTON", "QUESTION", "RISK"
};

static uint32_t tick_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)area;
    (void)px_map;
    lv_display_flush_ready(disp);
}

static int mkdir_p(const char *path)
{
    char tmp[512];
    size_t i, n;
    if (!path || !path[0]) {
        return -1;
    }
    snprintf(tmp, sizeof tmp, "%s", path);
    n = strlen(tmp);
    for (i = 1; i < n; i++) {
        if (tmp[i] != '/') {
            continue;
        }
        tmp[i] = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
            return -1;
        }
        tmp[i] = '/';
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

static const char *tmp_root(void)
{
    const char *t = getenv("TMPDIR");
    if (!t || t[0] != '/') {
        return "/tmp";
    }
    return t;
}

static int ensure(int w, int h)
{
    size_t sz;
    if (g_disp && g_w == w && g_h == h) {
        return 0;
    }
    if (g_disp) {
        lv_display_delete(g_disp);
        free(g_px);
        g_disp = NULL;
        g_px = NULL;
    }
    g_disp = lv_display_create(w, h);
    if (!g_disp) {
        return -1;
    }
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_XRGB8888);
    g_stride = (int)lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_XRGB8888);
    sz = (size_t)g_stride * (size_t)h;
    if (posix_memalign((void **)&g_px, 64, sz) != 0) {
        return -1;
    }
    memset(g_px, 0, sz);
    lv_display_set_buffers(g_disp, g_px, NULL, (uint32_t)sz,
        LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);
    g_w = w;
    g_h = h;
    return 0;
}

static void refresh(void)
{
    lv_obj_update_layout(lv_screen_active());
    lv_refr_now(g_disp);
}

static int shoot(const char *path)
{
    if (pf_png_write_xrgb(path, g_px, g_w, g_h, g_stride) != 0) {
        fprintf(stderr, "png failed %s\n", path);
        return -1;
    }
    printf("PNG %s\n", path);
    return 0;
}

static void record(const char *id, const char *check, int passed, const char *detail)
{
    const char *d = (detail && detail[0]) ? detail : "";
    const char *sep = (d[0]) ? ": " : "";
    if (!passed) {
        printf("[fail] %s-r0 %s%s%s\n", id, check, sep, d);
        g_hard_fail++;
    } else {
        printf("[hard-pass] %s-r0 %s\n", id, check);
        g_pass_n++;
    }
}

static int token_in(const char *text, const char *tok)
{
    size_t n = strlen(tok);
    const char *p = text;
    if (!text) {
        return 0;
    }
    while (*p) {
        if (strncmp(p, tok, n) == 0) {
            int start = (p == text || p[-1] == '\n' || p[-1] == ' ' || p[-1] == '\t');
            char a = p[n];
            int end = (a == 0 || a == '\n' || a == ' ' || a == '\t');
            if (start && end) {
                return 1;
            }
        }
        p++;
    }
    return 0;
}

static void walk_labels(lv_obj_t *obj, void (*fn)(const char *text, void *ud), void *ud)
{
    uint32_t i, n;
    if (!obj || lv_obj_is_hidden(obj)) {
        return;
    }
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *t = lv_label_get_text(obj);
        if (t) {
            fn(t, ud);
        }
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        walk_labels(lv_obj_get_child(obj, (int32_t)i), fn, ud);
    }
}

static int text_is_title(const char *text)
{
    size_t i;
    if (!text) {
        return 0;
    }
    for (i = 0; i < sizeof k_titles / sizeof k_titles[0]; i++) {
        if (strcmp(text, k_titles[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static void count_title(const char *text, void *ud)
{
    int *n = ud;
    if (text_is_title(text)) {
        (*n)++;
    }
}

struct tok_seen {
    int any;
    char found[64];
};

static void count_tok(const char *text, void *ud)
{
    struct tok_seen *c = ud;
    size_t i;
    for (i = 0; i < sizeof k_tokens / sizeof k_tokens[0]; i++) {
        if (token_in(text, k_tokens[i])) {
            c->any = 1;
            if (!c->found[0]) {
                snprintf(c->found, sizeof c->found, "%s", k_tokens[i]);
            }
        }
    }
}

static const char *child_label_text(lv_obj_t *obj)
{
    uint32_t i, n;
    if (!obj) {
        return NULL;
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(obj, (int32_t)i);
        if (c && lv_obj_check_type(c, &lv_label_class)) {
            return lv_label_get_text(c);
        }
    }
    return NULL;
}

struct box {
    lv_area_t a;
    const char *kind;
    const char *text;
    lv_obj_t *obj;
};

static int obj_is_ancestor(lv_obj_t *anc, lv_obj_t *obj)
{
    if (!anc || !obj) {
        return 0;
    }
    while (obj) {
        obj = lv_obj_get_parent(obj);
        if (obj == anc) {
            return 1;
        }
    }
    return 0;
}

static int collect_into(lv_obj_t *obj, struct box *boxes, int cap, int nb)
{
    uint32_t i, n;
    if (!obj || lv_obj_is_hidden(obj)) {
        return nb;
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(obj, (int32_t)i);
        const char *lab;
        if (!c || lv_obj_is_hidden(c)) {
            continue;
        }
        if (lv_obj_check_type(c, &lv_label_class)) {
            if (nb < cap) {
                lv_obj_get_coords(c, &boxes[nb].a);
                boxes[nb].kind = "label";
                boxes[nb].text = lv_label_get_text(c);
                boxes[nb].obj = c;
                nb++;
            }
            continue;
        }
        lab = child_label_text(c);
        if (lab && lv_obj_is_clickable(c)) {
            if (nb < cap) {
                lv_obj_get_coords(c, &boxes[nb].a);
                boxes[nb].kind = "button";
                boxes[nb].text = lab;
                boxes[nb].obj = c;
                nb++;
            }
        }
        nb = collect_into(c, boxes, cap, nb);
    }
    return nb;
}

static int collect_boxes(lv_obj_t *scr, struct box *boxes, int cap)
{
    return collect_into(scr, boxes, cap, 0);
}

static int areas_overlap(const lv_area_t *a, const lv_area_t *b)
{
    return !(a->x2 < b->x1 || b->x2 < a->x1 || a->y2 < b->y1 || b->y2 < a->y1);
}

static int is_install_action(const char *t)
{
    return t && (strcmp(t, "Install") == 0
        || strcmp(t, "Install\u2026") == 0
        || strcmp(t, "Yes, install now") == 0);
}

static void walk_focus(lv_obj_t *obj, int *bad)
{
    uint32_t i, n;
    const char *t;
    lv_group_t *g;
    if (!obj || lv_obj_is_hidden(obj) || *bad) {
        return;
    }
    t = child_label_text(obj);
    if (t && is_install_action(t)) {
        if (lv_obj_has_state(obj, LV_STATE_FOCUSED)
            || lv_obj_has_state(obj, LV_STATE_FOCUS_KEY)
            || lv_obj_has_state(obj, LV_STATE_CHECKED)) {
            *bad = 1;
        }
        g = lv_obj_get_group(obj);
        if (!g) {
            g = lv_group_get_default();
        }
        if (g && lv_group_get_focused(g) == obj) {
            *bad = 1;
        }
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        walk_focus(lv_obj_get_child(obj, (int32_t)i), bad);
    }
}

static void check_one_screen(const char *id)
{
    int n = 0;
    char detail[64];
    walk_labels(lv_screen_active(), count_title, &n);
    detail[0] = 0;
    if (n != 1) {
        snprintf(detail, sizeof detail, "%d view titles visible", n);
    }
    record(id, "one-screen", n == 1, detail);
}

static void check_no_tags(const char *id)
{
    struct tok_seen t;
    memset(&t, 0, sizeof t);
    walk_labels(lv_screen_active(), count_tok, &t);
    record(id, "no-tags", !t.any, t.found);
}

static void box_name(const struct box *b, char *buf, size_t n)
{
    if (b->text && b->text[0]) {
        snprintf(buf, n, "%.24s", b->text);
        return;
    }
    snprintf(buf, n, "%s", b->kind ? b->kind : "?");
}

static void check_bounds(const char *id, int w, int h)
{
    struct box boxes[64];
    int n = collect_boxes(lv_screen_active(), boxes, 64);
    char detail[512];
    int i, j, ok = 1;
    detail[0] = 0;
    if (n >= 64) {
        ok = 0;
        snprintf(detail, sizeof detail, "box list full");
    }
    for (i = 0; i < n; i++) {
        lv_area_t *a = &boxes[i].a;
        char name[32];
        int low = (boxes[i].kind && strcmp(boxes[i].kind, "label") == 0 && a->y2 > 776);
        if (low || a->x1 < 0 || a->y1 < 0 || a->x2 >= w || a->y2 >= h) {
            ok = 0;
            box_name(&boxes[i], name, sizeof name);
            snprintf(detail + strlen(detail), sizeof detail - strlen(detail),
                "%s%s [%d,%d]-[%d,%d]%s",
                detail[0] ? "; " : "", name,
                (int)a->x1, (int)a->y1, (int)a->x2, (int)a->y2,
                low ? " label bottom > 776" : " outside");
        }
    }
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
            if (obj_is_ancestor(boxes[i].obj, boxes[j].obj)
                || obj_is_ancestor(boxes[j].obj, boxes[i].obj)) {
                continue;
            }
            if (areas_overlap(&boxes[i].a, &boxes[j].a)) {
                char a0[32], b0[32];
                box_name(&boxes[i], a0, sizeof a0);
                box_name(&boxes[j], b0, sizeof b0);
                ok = 0;
                snprintf(detail + strlen(detail), sizeof detail - strlen(detail),
                    "%soverlap %s/%s", detail[0] ? "; " : "", a0, b0);
            }
        }
    }
    record(id, "bounds", ok, detail);
}

static void check_install_focus(const char *id)
{
    int bad = 0;
    walk_focus(lv_screen_active(), &bad);
    record(id, "install-focus", !bad,
        bad ? "install action is focused/checked" : "");
}

static void assert_all(const char *id, int w, int h)
{
    check_one_screen(id);
    check_no_tags(id);
    check_bounds(id, w, h);
    check_install_focus(id);
}

static void draw_ready(void) { pf_installer_draw_progress("ready"); }
static void draw_pass1(void) { pf_installer_draw_progress("pass1"); }
static void draw_pass2(void) { pf_installer_draw_progress("pass2"); }
static void draw_verify(void) { pf_installer_draw_progress("verify"); }
static void draw_extract(void) { pf_installer_draw_progress("extract"); }

static void draw_e05(void)
{
    pf_installer_draw_error("E-05", "eMMC read error", "a read failed", NULL);
}

static void draw_e03(void)
{
    pf_installer_draw_error("E-03", "not enough space", "the card is too small",
        "use a larger card");
}

static void draw_c1(void)
{
    pf_installer_draw_consent1("3f9a1c27b0e4", "15600000000", "373200000", "OK");
}

static void draw_c1fw(void)
{
    pf_installer_draw_consent1("3f9a1c27b0e4", "15600000000", "373200000",
        "2 warnings (unknown versions, continuing)");
}

static void draw_c1_long(void)
{
    pf_installer_draw_consent1("3f9a1c27b0e4deadbeef", "999000000000000",
        "888000000000000",
        "Copied (12 files newer than expected; usually fine). "
        "The original backup stays on this card.");
}

static void draw_c2(void)
{
    pf_installer_draw_consent2(
        "This replaces the frame\u2019s original software with PF1007. "
        "The original can only come back from the backup on this card. "
        "Afterwards the frame starts without the card.",
        "Keep the card: it\u2019s your backup. If anything goes wrong, "
        "it can bring the frame back.");
}

static void draw_locked(void) { pf_installer_draw_confirm(1); }
static void draw_open(void) { pf_installer_draw_confirm(0); }
static void draw_c1_over_raw(void)
{
    pf_installer_draw_consent1("3f9a1c27b0e4", "99999999999999999999999999",
        NULL, "OK");
}
static void draw_c1_over_u64(void)
{
    pf_installer_draw_consent1("3f9a1c27b0e4", "18446744073709551615",
        NULL, "OK");
}
static void draw_nn(void) { pf_installer_draw_notnow(); }
static void draw_un(void) { pf_installer_draw_unavailable(); }
static void draw_dn(void) { pf_installer_draw_done(); }

static long elapsed_us(const struct timespec *a, const struct timespec *b)
{
    return (long)(b->tv_sec - a->tv_sec) * 1000000L
        + (long)(b->tv_nsec - a->tv_nsec) / 1000L;
}

static int run_one(const char *dir, const char *id, void (*draw)(void))
{
    char path[512];
    int wr;
    struct timespec t0, t1;
    long ms;
    if (ensure(1280, 800) != 0) {
        fprintf(stderr, "display 1280x800 failed\n");
        return -1;
    }
    clock_gettime(CLOCK_MONOTONIC, &t0);
    draw();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = elapsed_us(&t0, &t1);
    printf("build-us %s %ld\n", id, ms);
    if (strcmp(id, "10-consent-2") == 0) {
        g_us_consent2 = ms;
    }
    refresh();
    assert_all(id, 1280, 800);
    wr = snprintf(path, sizeof path, "%s/%s.land.png", dir, id);
    if (wr < 0 || (size_t)wr >= sizeof path) {
        return -1;
    }
    return shoot(path);
}

static int rm_walk(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st;
    (void)ftw;
    if (type == FTW_DP || type == FTW_DNR) {
        rmdir(path);
    } else {
        unlink(path);
    }
    return 0;
}

static lv_obj_t *find_label(lv_obj_t *obj, const char *text)
{
    uint32_t i, n;
    if (!obj || lv_obj_is_hidden(obj) || !text) {
        return NULL;
    }
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char *t = lv_label_get_text(obj);
        if (t && strcmp(t, text) == 0) {
            return obj;
        }
    }
    n = lv_obj_get_child_count(obj);
    for (i = 0; i < n; i++) {
        lv_obj_t *f = find_label(lv_obj_get_child(obj, (int32_t)i), text);
        if (f) {
            return f;
        }
    }
    return NULL;
}

static int label_y(const char *text, int *y)
{
    lv_obj_t *l = find_label(lv_screen_active(), text);
    lv_area_t a;
    if (!l) {
        return -1;
    }
    lv_obj_get_coords(l, &a);
    *y = (int)a.y1;
    return 0;
}

static void expect_y(const char *id, const char *text, int want)
{
    int y = -1;
    char detail[96];
    int ok;
    detail[0] = 0;
    ok = label_y(text, &y) == 0 && y == want;
    if (!ok) {
        snprintf(detail, sizeof detail, "%s y %d want %d", text, y, want);
    }
    record(id, "place", ok, detail);
}

static uint32_t bg_rgb(lv_obj_t *obj)
{
    return lv_color_to_u32(lv_obj_get_style_bg_color(obj, LV_PART_MAIN)) & 0xFFFFFFu;
}

static uint32_t text_rgb(lv_obj_t *obj)
{
    return lv_color_to_u32(lv_obj_get_style_text_color(obj, LV_PART_MAIN)) & 0xFFFFFFu;
}

static void expect_color(const char *id, const char *text, uint32_t want)
{
    lv_obj_t *l = find_label(lv_screen_active(), text);
    uint32_t got = l ? text_rgb(l) : 0xffffffffu;
    char detail[96];
    int ok;
    want &= 0xFFFFFFu;
    ok = l != NULL && got == want;
    detail[0] = 0;
    if (!ok) {
        snprintf(detail, sizeof detail, "%s color %06x want %06x",
            text, got, want);
    }
    record(id, "color", ok, detail);
}

static void check_consent1_style(void)
{
    draw_c1();
    refresh();
    expect_color("consent-1-style", "15.6 GB", pf_theme_color(PF_C_TEXT));
    expect_color("consent-1-style", "373.2 MB compressed on this card",
        pf_theme_color(PF_C_TEXT_2));
    expect_color("consent-1-style", pf_copy_c1_path, pf_theme_color(PF_C_TEXT_2));
    expect_color("consent-1-style", pf_copy_c1_fw_ok, pf_theme_color(PF_C_TEXT));
    expect_y("consent-1-style", "15.6 GB", 375);
}

static void ptr_read(lv_indev_t *in, lv_indev_data_t *data)
{
    (void)in;
    data->point = g_ptr;
    data->state = g_ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static uint32_t fake_tick(void)
{
    return g_fake_ms;
}

static void point_at(lv_obj_t *obj)
{
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    g_ptr.x = (a.x1 + a.x2) / 2;
    g_ptr.y = (a.y1 + a.y2) / 2;
}

static void ptr_set(int down)
{
    g_ptr_down = down;
    lv_indev_read(g_in);
}

static void draw_err_code(void);

static int ui_fail(const char *msg)
{
    fprintf(stderr, "ui-events: %s\n", msg);
    return 2;
}

static lv_obj_t *button_named(const char *text)
{
    lv_obj_t *label = find_label(lv_screen_active(), text);
    return label ? lv_obj_get_parent(label) : NULL;
}

static void tap_button(lv_obj_t *obj)
{
    point_at(obj);
    ptr_set(1);
    ptr_set(0);
}

/* Real handlers. Production still decides what is acted on. */
static int run_ui_events(void)
{
    lv_obj_t *btn;
    lv_timer_t *tm;

    lv_init();
    g_fake_ms = 10000;
    lv_tick_set_cb(fake_tick);
    if (ensure(1280, 800) != 0) {
        return ui_fail("display failed");
    }
    if (!g_in) {
        g_in = lv_indev_create();
        lv_indev_set_type(g_in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(g_in, ptr_read);
        tm = lv_indev_get_read_timer(g_in);
        if (tm) {
            lv_timer_pause(tm);
        }
    }
    g_ptr_down = 0;
    pf_installer_debug_reset();

    draw_ready();
    draw_pass1();
    draw_pass2();
    draw_verify();
    draw_extract();
    g_err_code = "E-01";
    draw_err_code();
    draw_nn();
    draw_dn();
    draw_un();

    draw_c1();
    refresh();
    ptr_set(0);
    btn = button_named(pf_copy_c1_next);
    if (!btn) {
        return ui_fail("next missing");
    }
    tap_button(btn);
    if (pf_installer_debug_next() != 2 || pf_installer_debug_decision()[0] != 0) {
        return ui_fail("next did not advance");
    }

    pf_installer_debug_reset();
    g_fake_ms = 20000;
    draw_c2();
    refresh();
    ptr_set(0);
    btn = button_named(pf_copy_c2_install);
    if (!btn) {
        return ui_fail("install missing");
    }
    g_fake_ms = 20499;
    tap_button(btn);
    if (pf_installer_debug_next() != 0 || pf_installer_debug_decision()[0] != 0) {
        return ui_fail("install before 500 ms acted");
    }
    g_fake_ms = 20500;
    tap_button(btn);
    if (pf_installer_debug_next() != 3 || pf_installer_debug_decision()[0] != 0) {
        return ui_fail("install after 500 ms did not advance");
    }

    pf_installer_debug_reset();
    g_fake_ms = 30000;
    draw_locked();
    refresh();
    ptr_set(0);
    btn = button_named(pf_copy_confirm_back);
    if (!btn) {
        return ui_fail("back missing");
    }
    g_fake_ms = 30499;
    tap_button(btn);
    if (pf_installer_debug_next() != 0 || pf_installer_debug_decision()[0] != 0) {
        return ui_fail("go back before 500 ms acted");
    }
    g_fake_ms = 30500;
    tap_button(btn);
    if (pf_installer_debug_next() != 2) {
        return ui_fail("go back after 500 ms did not return");
    }

    pf_installer_debug_reset();
    g_fake_ms = 40000;
    draw_locked();
    refresh();
    ptr_set(0);
    btn = button_named(pf_copy_confirm_yes);
    if (!btn) {
        return ui_fail("locked yes missing");
    }
    /* The locked control is not clickable. Deliver the handler directly. */
    lv_obj_send_event(btn, LV_EVENT_PRESSED, NULL);
    lv_obj_send_event(btn, LV_EVENT_CLICKED, NULL);
    if (pf_installer_debug_decision()[0] != 0 || pf_installer_debug_next() != 0) {
        return ui_fail("locked yes acted");
    }

    pf_installer_debug_reset();
    g_fake_ms = 50000;
    draw_open();
    refresh();
    ptr_set(0);
    btn = button_named(pf_copy_confirm_yes);
    if (!btn) {
        return ui_fail("open yes missing");
    }
    tap_button(btn);
    if (strcmp(pf_installer_debug_decision(), "install") != 0) {
        fprintf(stderr, "ui-events: accept decision %s\n",
            pf_installer_debug_decision());
        return 2;
    }
    return 0;
}

static int run_modes(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--ui-events") == 0) {
        return run_ui_events();
    }
    if (argc < 2 || strncmp(argv[1], "--run-", 6) != 0) {
        return -1;
    }
    if (strcmp(argv[1], "--run-notnow") == 0) {
        return pf_installer_run_notnow();
    }
    if (strcmp(argv[1], "--run-unavailable") == 0) {
        return pf_installer_run_unavailable();
    }
    if (strcmp(argv[1], "--run-done") == 0) {
        return pf_installer_run_done();
    }
    if (strcmp(argv[1], "--run-progress") == 0) {
        if (argc < 3) {
            return 2;
        }
        return pf_installer_run_progress(argv[2]);
    }
    fprintf(stderr, "unknown %s\n", argv[1]);
    return 2;
}

static void draw_err_code(void)
{
    pf_installer_draw_error(g_err_code, NULL, NULL, NULL);
}

static void check_copy_strings(void)
{
    int saw_ready = 0;
    int saw_times = 0;
    int saw_55 = 0;
    int saw_url = 0;
    int saw_done = 0;
    int saw_keep = 0;

    draw_ready();
    refresh();
    saw_ready = find_label(lv_screen_active(), "Getting ready") != NULL;
    saw_times = find_label(lv_screen_active(), "About 12 min") != NULL
        && find_label(lv_screen_active(), "About 24 min") != NULL
        && find_label(lv_screen_active(), "About 3 min") != NULL
        && strcmp(pf_copy_step_time(0), "About 1 min") == 0
        && strcmp(pf_copy_step_time(1), "About 12 min") == 0
        && strcmp(pf_copy_step_time(2), "About 24 min") == 0
        && strcmp(pf_copy_step_time(3), "About 12 min") == 0
        && strcmp(pf_copy_step_time(4), "About 3 min") == 0;
    saw_55 = find_label(lv_screen_active(), pf_copy_keep_body) != NULL
        && strstr(pf_copy_keep_body, "About 55 minutes") != NULL;
    record("copy", "ready-label", saw_ready, saw_ready ? "" : "Getting ready missing");
    record("copy", "step-times", saw_times, saw_times ? "" : "step time hint missing");
    record("copy", "keep-55", saw_55, saw_55 ? "" : "55 minute line missing");

    g_err_code = "E-05";
    draw_err_code();
    refresh();
    saw_url = find_label(lv_screen_active(), pf_copy_error_step2) != NULL
        && strstr(pf_copy_error_step2, "\ngithub.com/") != NULL;
    record("copy", "url-break", saw_url, saw_url ? "" : "github.com line break missing");

    draw_dn();
    refresh();
    saw_done = find_label(lv_screen_active(), pf_copy_done_body) != NULL;
    saw_keep = find_label(lv_screen_active(), pf_copy_done_keep) != NULL;
    record("copy", "done-body", saw_done, saw_done ? "" : "done body missing");
    record("copy", "done-keep", saw_keep, saw_keep ? "" : "done keep missing");
}

static void check_consent1_geom(void)
{
    lv_obj_t *title;
    lv_obj_t *body;
    lv_obj_t *panel;
    int y = -1;
    char detail[64];

    pf_installer_draw_consent1("3f9a1c27b0e4", "1900000000", NULL, "OK");
    refresh();
    assert_all("consent-1-geom", 1280, 800);
    expect_y("consent-1-geom", pf_copy_c1_lead, 221);
    expect_y("consent-1-geom", pf_copy_c1_row0, 334);
    expect_y("consent-1-geom", "1.9 GB", 375);
    expect_y("consent-1-geom", pf_copy_c1_row1, 432);
    expect_y("consent-1-geom", pf_copy_c1_fw_ok, 473);
    expect_y("consent-1-geom", pf_copy_c1_row2, 530);
    expect_y("consent-1-geom", pf_copy_c1_path, 571);
    title = find_label(lv_screen_active(), pf_copy_c1_priv_title);
    body = find_label(lv_screen_active(), pf_copy_c1_priv_body);
    panel = title ? lv_obj_get_parent(title) : NULL;
    detail[0] = 0;
    if (!panel || (int)lv_obj_get_height(panel) != 404 || (int)lv_obj_get_y(panel) != 225) {
        snprintf(detail, sizeof detail, "panel %d,%d h %d",
            panel ? (int)lv_obj_get_y(panel) : -1,
            panel ? (int)lv_obj_get_x(panel) : -1,
            panel ? (int)lv_obj_get_height(panel) : -1);
        record("consent-1-geom", "panel", 0, detail);
    } else {
        record("consent-1-geom", "panel", 1, "");
    }
    y = -1;
    if (title) {
        lv_area_t a;
        lv_obj_get_coords(title, &a);
        y = (int)a.y1;
    }
    record("consent-1-geom", "priv-title", y == 261, y == 261 ? "" : "title y");
    y = -1;
    if (body) {
        lv_area_t a;
        lv_obj_get_coords(body, &a);
        y = (int)a.y1;
    }
    record("consent-1-geom", "priv-body", y == 320, y == 320 ? "" : "body y");
}

static void check_press_and_settle(void)
{
    lv_obj_t *next;
    lv_obj_t *install;
    lv_obj_t *notnow;
    lv_timer_t *tm;
    uint32_t idle;
    uint32_t pressed;
    uint32_t want;
    char detail[96];

    g_fake_ms = 10000;
    lv_tick_set_cb(fake_tick);
    if (!g_in) {
        g_in = lv_indev_create();
        lv_indev_set_type(g_in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(g_in, ptr_read);
        tm = lv_indev_get_read_timer(g_in);
        if (tm) {
            lv_timer_pause(tm);
        }
    }
    g_ptr_down = 0;
    pf_installer_debug_reset();
    draw_c1();
    refresh();
    /* view_load latches wait-until-release. A release clears it so this
     * press is a new gesture, not the one the screen change dropped. */
    ptr_set(0);
    next = find_label(lv_screen_active(), pf_copy_c1_next);
    next = next ? lv_obj_get_parent(next) : NULL;
    detail[0] = 0;
    if (!next) {
        record("press", "next", 0, "missing");
        return;
    }
    idle = bg_rgb(next);
    point_at(next);
    ptr_set(1);
    pressed = bg_rgb(next);
    want = pf_theme_color(PF_C_ACCENT_2) & 0xFFFFFFu;
    if (!lv_obj_has_state(next, LV_STATE_PRESSED) || pressed != want || pressed == idle) {
        snprintf(detail, sizeof detail, "state %d color %06x want %06x idle %06x",
            lv_obj_has_state(next, LV_STATE_PRESSED) ? 1 : 0,
            pressed, want, idle);
        record("press", "feedback", 0, detail);
    } else {
        record("press", "feedback", 1, "");
    }
    ptr_set(0);
    if (pf_installer_debug_next() != 2) {
        record("press", "next-click", 0, "consent-2 was not requested");
    } else {
        record("press", "next-click", 1, "");
    }

    /* Finger goes down again before consent-2 exists, then the view loads. */
    pf_installer_debug_reset();
    point_at(next);
    g_ptr_down = 1;
    g_fake_ms = 20000;
    draw_c2();
    refresh();
    ptr_set(1);
    ptr_set(0);
    if (pf_installer_debug_decision()[0] != 0 || pf_installer_debug_next() != 0) {
        snprintf(detail, sizeof detail, "decision %s next %d",
            pf_installer_debug_decision(), pf_installer_debug_next());
        record("transition", "drop", 0, detail);
    } else {
        record("transition", "drop", 1, "");
    }

    notnow = find_label(lv_screen_active(), pf_copy_c2_notnow);
    notnow = notnow ? lv_obj_get_parent(notnow) : NULL;
    install = find_label(lv_screen_active(), pf_copy_c2_install);
    install = install ? lv_obj_get_parent(install) : NULL;
    if (!notnow || !install) {
        record("settle", "buttons", 0, "missing");
        return;
    }
    pf_installer_debug_reset();
    g_fake_ms = 20499;
    point_at(notnow);
    ptr_set(1);
    ptr_set(0);
    point_at(install);
    ptr_set(1);
    ptr_set(0);
    if (pf_installer_debug_decision()[0] != 0 || pf_installer_debug_next() != 0) {
        record("settle", "early", 0, "press before 500 ms acted");
    } else {
        record("settle", "early", 1, "");
    }
    pf_installer_debug_reset();
    g_fake_ms = 20500;
    point_at(notnow);
    ptr_set(1);
    ptr_set(0);
    if (strcmp(pf_installer_debug_decision(), "notnow") != 0) {
        snprintf(detail, sizeof detail, "decision %s", pf_installer_debug_decision());
        record("settle", "late", 0, detail);
    } else {
        record("settle", "late", 1, "");
    }

    /* Go back uses the same 500 ms arm as consent-2. */
    pf_installer_debug_reset();
    g_fake_ms = 40000;
    draw_locked();
    refresh();
    ptr_set(0);
    {
        lv_obj_t *back = find_label(lv_screen_active(), pf_copy_confirm_back);
        back = back ? lv_obj_get_parent(back) : NULL;
        if (!back) {
            record("settle", "back", 0, "missing");
            return;
        }
        g_fake_ms = 40499;
        point_at(back);
        ptr_set(1);
        ptr_set(0);
        if (pf_installer_debug_next() != 0) {
            record("settle", "back-early", 0, "Go back before 500 ms acted");
        } else {
            record("settle", "back-early", 1, "");
        }
        pf_installer_debug_reset();
        g_fake_ms = 40500;
        point_at(back);
        ptr_set(1);
        ptr_set(0);
        if (pf_installer_debug_next() != 2) {
            snprintf(detail, sizeof detail, "next %d", pf_installer_debug_next());
            record("settle", "back-late", 0, detail);
        } else {
            record("settle", "back-late", 1, "");
        }
    }
}

static int prep_pointer(void)
{
    lv_timer_t *tm;

    if (ensure(1280, 800) != 0) {
        return -1;
    }
    g_fake_ms = 1000;
    lv_tick_set_cb(fake_tick);
    if (!g_in) {
        g_in = lv_indev_create();
        lv_indev_set_type(g_in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(g_in, ptr_read);
        tm = lv_indev_get_read_timer(g_in);
        if (tm) {
            lv_timer_pause(tm);
        }
    }
    g_ptr_down = 0;
    return 0;
}

static void pump_to(uint32_t ms)
{
    g_fake_ms = ms;
    lv_timer_handler();
}

static void tap(lv_obj_t *obj)
{
    point_at(obj);
    ptr_set(1);
    ptr_set(0);
}

static void show_locked(uint32_t base)
{
    g_fake_ms = base;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    pf_installer_draw_confirm(1);
    refresh();
    /* view_load latches wait-until-release. A release clears it. */
    ptr_set(0);
    pf_installer_debug_arm_confirm();
}

static void expect_decision(const char *id, const char *check, const char *want)
{
    const char *got = pf_installer_debug_decision();
    char detail[96];
    if (strcmp(got, want) != 0) {
        snprintf(detail, sizeof detail, "decision [%s] want [%s]", got, want);
        record(id, check, 0, detail);
    } else {
        record(id, check, 1, "");
    }
}

static void expect_flag(const char *id, const char *check, int got, int want)
{
    char detail[64];
    if (got != want) {
        snprintf(detail, sizeof detail, "got %d want %d", got, want);
        record(id, check, 0, detail);
    } else {
        record(id, check, 1, "");
    }
}

/* Finger is already down at `at` before the next screen is drawn. The first
 * read is after the load, so a missing wait-until-release is a new press. */
static void hold_across(uint32_t base, lv_point_t at, void (*draw)(void))
{
    g_fake_ms = base;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    g_ptr = at;
    g_ptr_down = 1;
    draw();
    refresh();
}

static int learn_point(void (*draw)(void), const char *label, lv_point_t *out)
{
    lv_obj_t *b;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    g_fake_ms = 1000;
    draw();
    refresh();
    ptr_set(0);
    b = button_named(label);
    if (!b) {
        return -1;
    }
    point_at(b);
    *out = g_ptr;
    return 0;
}

static void check_confirm_lock(void)
{
    lv_obj_t *yes;
    lv_obj_t *back;
    lv_obj_t *install;
    lv_obj_t *notnow;
    lv_point_t yes_at;
    lv_point_t install_at;
    lv_point_t notnow_at;
    lv_point_t back_at;

    if (prep_pointer() != 0) {
        record("confirm-lock", "display", 0, "no display");
        return;
    }

    /* (a) A tap at +999 ms is ignored. The screen is still locked. */
    show_locked(10000);
    pump_to(10999);
    expect_flag("confirm-lock", "locked-999", pf_installer_debug_unlocked(), 0);
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes", 0, "missing");
        return;
    }
    tap(yes);
    expect_decision("confirm-lock", "tap-999", "");
    expect_flag("confirm-lock", "still-locked", pf_installer_debug_unlocked(), 0);

    /* (b) A fresh timeline. A tap at +1000 ms installs. */
    show_locked(20000);
    pump_to(21000);
    expect_flag("confirm-lock", "unlocked-1000", pf_installer_debug_unlocked(), 1);
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-open", 0, "missing");
        return;
    }
    tap(yes);
    expect_decision("confirm-lock", "tap-1000", "install");
    expect_flag("confirm-lock", "armed-cleared", pf_installer_debug_yes_armed(), 0);

    /* (d) A second click without a new press does not install again. */
    pf_installer_debug_clear_decision();
    lv_obj_send_event(yes, LV_EVENT_CLICKED, NULL);
    expect_decision("confirm-lock", "second-click", "");

    /* (c) Press while locked, hold across the unlock, release: no install. */
    show_locked(30000);
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-hold", 0, "missing");
        return;
    }
    pump_to(30999);
    point_at(yes);
    ptr_set(1);
    expect_flag("confirm-lock", "armed-before-unlock",
        pf_installer_debug_yes_armed(), 0);
    pump_to(31000);
    expect_flag("confirm-lock", "armed-at-unlock",
        pf_installer_debug_yes_armed(), 0);
    g_fake_ms = 31001;
    ptr_set(0);
    expect_decision("confirm-lock", "held-across-unlock", "");
    expect_flag("confirm-lock", "armed-after-release",
        pf_installer_debug_yes_armed(), 0);

    /* Locked Yes does not arm from a press event while g_unlocked is 0.
     * The pointer does not deliver PRESSED to the disabled button. */
    show_locked(35000);
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-direct", 0, "missing");
        return;
    }
    lv_obj_send_event(yes, LV_EVENT_PRESSED, NULL);
    expect_flag("confirm-lock", "press-while-locked",
        pf_installer_debug_yes_armed(), 0);
    expect_flag("confirm-lock", "press-stays-locked",
        pf_installer_debug_unlocked(), 0);
    lv_obj_send_event(yes, LV_EVENT_CLICKED, NULL);
    expect_decision("confirm-lock", "click-while-locked", "");

    /* Armed from an open confirm is cleared when the next confirm is drawn. */
    g_fake_ms = 36000;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    pf_installer_draw_confirm(0);
    refresh();
    ptr_set(0);
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-open-draw", 0, "missing");
        return;
    }
    point_at(yes);
    ptr_set(1);
    expect_flag("confirm-lock", "armed-on-open", pf_installer_debug_yes_armed(), 1);
    pf_installer_draw_confirm(1);
    refresh();
    expect_flag("confirm-lock", "armed-reset-on-draw",
        pf_installer_debug_yes_armed(), 0);

    if (learn_point(draw_open, pf_copy_confirm_yes, &yes_at) != 0
        || learn_point(draw_c2, pf_copy_c2_install, &install_at) != 0
        || learn_point(draw_c2, pf_copy_c2_notnow, &notnow_at) != 0
        || learn_point(draw_locked, pf_copy_confirm_back, &back_at) != 0) {
        record("confirm-lock", "learn", 0, "button missing");
        return;
    }

    /* (e) Finger already down on Yes when confirm loads. Release after
     * unlock must not install. A later fresh tap must. */
    hold_across(40000, yes_at, draw_locked);
    pf_installer_debug_arm_confirm();
    pump_to(41000);
    ptr_set(1);
    ptr_set(0);
    expect_decision("confirm-lock", "queued-yes", "");
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-after-queue", 0, "missing");
        return;
    }
    tap(yes);
    expect_decision("confirm-lock", "fresh-yes-after-queue", "install");

    /* (f) The same held finger on consent-2 and Go back. */
    hold_across(50000, install_at, draw_c2);
    g_fake_ms = 50500;
    ptr_set(1);
    ptr_set(0);
    expect_flag("confirm-lock", "queued-install", pf_installer_debug_next(), 0);
    expect_decision("confirm-lock", "queued-install-decision", "");

    hold_across(51000, notnow_at, draw_c2);
    g_fake_ms = 51500;
    ptr_set(1);
    ptr_set(0);
    expect_decision("confirm-lock", "queued-notnow", "");

    hold_across(52000, back_at, draw_locked);
    g_fake_ms = 52500;
    ptr_set(1);
    ptr_set(0);
    expect_flag("confirm-lock", "queued-back", pf_installer_debug_next(), 0);

    /* (g) Already-unlocked confirm still ignores a finger held across load. */
    hold_across(60000, yes_at, draw_open);
    ptr_set(1);
    ptr_set(0);
    expect_decision("confirm-lock", "queued-open-yes", "");
    yes = button_named(pf_copy_confirm_yes);
    if (!yes) {
        record("confirm-lock", "yes-open-queue", 0, "missing");
        return;
    }
    tap(yes);
    expect_decision("confirm-lock", "fresh-open-yes", "install");

    /* 500 ms arm on Not now and Go back. 499 misses, 500 hits. */
    g_fake_ms = 70000;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    draw_c2();
    refresh();
    ptr_set(0);
    notnow = button_named(pf_copy_c2_notnow);
    if (!notnow) {
        record("confirm-lock", "notnow", 0, "missing");
        return;
    }
    g_fake_ms = 70499;
    tap(notnow);
    expect_decision("confirm-lock", "notnow-499", "");
    g_fake_ms = 80000;
    pf_installer_debug_reset();
    draw_c2();
    refresh();
    ptr_set(0);
    notnow = button_named(pf_copy_c2_notnow);
    if (!notnow) {
        record("confirm-lock", "notnow-late", 0, "missing");
        return;
    }
    g_fake_ms = 80500;
    tap(notnow);
    expect_decision("confirm-lock", "notnow-500", "notnow");

    g_fake_ms = 90000;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    draw_locked();
    refresh();
    ptr_set(0);
    back = button_named(pf_copy_confirm_back);
    if (!back) {
        record("confirm-lock", "back", 0, "missing");
        return;
    }
    g_fake_ms = 90499;
    tap(back);
    expect_flag("confirm-lock", "back-499", pf_installer_debug_next(), 0);
    g_fake_ms = 100000;
    pf_installer_debug_reset();
    draw_locked();
    refresh();
    ptr_set(0);
    back = button_named(pf_copy_confirm_back);
    if (!back) {
        record("confirm-lock", "back-late", 0, "missing");
        return;
    }
    g_fake_ms = 100500;
    tap(back);
    expect_flag("confirm-lock", "back-500", pf_installer_debug_next(), 2);

    /* view_load clears a click arm and a press target from the screen leaving. */
    g_fake_ms = 110000;
    g_ptr_down = 0;
    pf_installer_debug_reset();
    draw_c2();
    refresh();
    ptr_set(0);
    install = button_named(pf_copy_c2_install);
    if (!install) {
        record("confirm-lock", "install", 0, "missing");
        return;
    }
    g_fake_ms = 110500;
    point_at(install);
    ptr_set(1);
    expect_flag("confirm-lock", "click-armed-set",
        pf_installer_debug_click_armed(), 1);
    expect_flag("confirm-lock", "press-set",
        pf_installer_debug_press_pending(), 1);
    draw_locked();
    refresh();
    expect_flag("confirm-lock", "click-armed-cleared",
        pf_installer_debug_click_armed(), 0);
    expect_flag("confirm-lock", "press-cleared",
        pf_installer_debug_press_pending(), 0);
}

struct size_hit {
    int gb;
    int num;
};

static void see_size_text(const char *text, void *ud)
{
    struct size_hit *h = ud;
    const char *p;
    if (!text) {
        return;
    }
    if (strstr(text, "GB") || strstr(text, "MB") || strstr(text, "KB")
        || strstr(text, " B")) {
        h->gb = 1;
    }
    for (p = text; *p; p++) {
        if (*p >= '0' && *p <= '9') {
            h->num = 1;
            break;
        }
    }
}

static void expect_size_word(const char *id, const char *raw, const char *want,
    int digits_ok)
{
    struct size_hit hit;
    char detail[96];

    pf_installer_draw_consent1("3f9a1c27b0e4", raw, NULL, "OK");
    refresh();
    if (!find_label(lv_screen_active(), want)) {
        snprintf(detail, sizeof detail, "missing [%s]", want);
        record(id, "label", 0, detail);
    } else {
        record(id, "label", 1, "");
    }
    hit.gb = 0;
    hit.num = 0;
    walk_labels(lv_screen_active(), see_size_text, &hit);
    if (!digits_ok && (hit.gb || hit.num)) {
        record(id, "no-number", 0, "rendered a number");
    } else if (digits_ok && !hit.num) {
        record(id, "has-number", 0, "rendered no number");
    } else {
        record(id, digits_ok ? "has-number" : "no-number", 1, "");
    }
}

static void check_size_bounds(void)
{
    if (ensure(1280, 800) != 0) {
        record("size-bounds", "display", 0, "no display");
        return;
    }
    expect_size_word("size-bounds", "9223372036854775807", "9223372036.9 GB", 1);
    expect_size_word("size-bounds", "9223372036854775808", "unavailable", 0);
    expect_size_word("size-bounds", "9999999999999999999", "unavailable", 0);
    expect_size_word("size-bounds", "99999999999999999999999999", "unavailable", 0);
    expect_size_word("size-bounds", "18446744073709551615", "unavailable", 0);
    expect_size_word("size-bounds", "0", "0 B", 1);
    expect_size_word("size-bounds", "01", "1 B", 1);
    expect_size_word("size-bounds", "n/a", "n/a", 0);
    expect_size_word("size-bounds", "", "unavailable", 0);
}

static int run_confirm_lock_mode(void)
{
    lv_init();
    check_confirm_lock();
    printf("assertion summary: hard-pass=%d expected-fail=0 unexpected-pass=0 fail=%d\n",
        g_pass_n, g_hard_fail);
    return g_hard_fail ? 1 : 0;
}

static int run_size_bounds_mode(void)
{
    lv_init();
    check_size_bounds();
    printf("assertion summary: hard-pass=%d expected-fail=0 unexpected-pass=0 fail=%d\n",
        g_pass_n, g_hard_fail);
    return g_hard_fail ? 1 : 0;
}

int main(int argc, char **argv)
{
    char dirbuf[512];
    const char *dir;
    size_t i;
    int mode;

    if (argc >= 2 && strcmp(argv[1], "--confirm-lock-only") == 0) {
        return run_confirm_lock_mode();
    }
    if (argc >= 2 && strcmp(argv[1], "--size-bounds-only") == 0) {
        return run_size_bounds_mode();
    }
    mode = run_modes(argc, argv);
    if (mode >= 0) {
        return mode;
    }
    struct {
        const char *id;
        void (*draw)(void);
    } shots[] = {
        { "01-progress-ready", draw_ready },
        { "02-progress-pass1", draw_pass1 },
        { "03-progress-pass2", draw_pass2 },
        { "04-progress-verify", draw_verify },
        { "05-progress-extract", draw_extract },
        { "06-error-E-05", draw_e05 },
        { "07-error-E-03", draw_e03 },
        { "08-consent-1", draw_c1 },
        { "09-consent-1-fw-warnings", draw_c1fw },
        { "10-consent-2", draw_c2 },
        { "11-confirm-locked", draw_locked },
        { "12-confirm", draw_open },
        { "13-not-now", draw_nn },
        { "14-unavailable-E-20", draw_un },
        { "15-done", draw_dn },
        { "16-consent-1-oversize-raw", draw_c1_over_raw },
        { "17-consent-1-oversize-u64", draw_c1_over_u64 },
    };

    g_keep_dir = getenv("PF_INSTALLER_KEEP_SHOTS") != NULL;
    if (argc >= 2 && argv[1][0] != '-') {
        dir = argv[1];
        g_keep_dir = 1;
        if (mkdir_p(dir) != 0) {
            fprintf(stderr, "mkdir %s: %s\n", dir, strerror(errno));
            return 1;
        }
    } else {
        int wr = snprintf(dirbuf, sizeof dirbuf, "%s/installer-screens.XXXXXX",
            tmp_root());
        if (wr < 0 || (size_t)wr >= sizeof dirbuf) {
            fprintf(stderr, "TMPDIR path too long\n");
            return 1;
        }
        if (!mkdtemp(dirbuf)) {
            fprintf(stderr, "mkdtemp: %s\n", strerror(errno));
            return 1;
        }
        dir = dirbuf;
    }

    lv_init();
    lv_tick_set_cb(tick_cb);

    /* Portrait r90 is skipped: the installer is landscape only. */
    printf("portrait r90 skipped: landscape only\n");

    for (i = 0; i < sizeof shots / sizeof shots[0]; i++) {
        if (run_one(dir, shots[i].id, shots[i].draw) != 0) {
            return 1;
        }
    }

    /* Long size and firmware values. Bounds only; not a saved shot. */
    if (ensure(1280, 800) != 0) {
        fprintf(stderr, "display 1280x800 failed\n");
        return 1;
    }
    draw_c1_long();
    refresh();
    assert_all("consent-1-long", 1280, 800);

    check_copy_strings();
    check_consent1_geom();
    check_consent1_style();
    {
        int ei;
        int nerr = pf_copy_error_count();
        if (nerr < 1) {
            record("error-codes", "count", 0, "none");
        }
        for (ei = 0; ei < nerr; ei++) {
            char id[32];
            struct timespec t0, t1;
            long ms;
            g_err_code = pf_copy_error_code(ei);
            snprintf(id, sizeof id, "error-%s", g_err_code[0] ? g_err_code : "empty");
            clock_gettime(CLOCK_MONOTONIC, &t0);
            draw_err_code();
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ms = elapsed_us(&t0, &t1);
            if (ms > g_us_error_max) {
                g_us_error_max = ms;
            }
            printf("build-us %s %ld\n", id, ms);
            refresh();
            check_bounds(id, 1280, 800);
        }
    }
    check_press_and_settle();
    check_confirm_lock();
    check_size_bounds();

    printf("build-us consent-2 %ld\n", g_us_consent2);
    printf("build-us error-max %ld\n", g_us_error_max);
    printf("shots dir %s\n", dir);
    printf("assertion summary: hard-pass=%d expected-fail=0 unexpected-pass=0 fail=%d\n",
        g_pass_n, g_hard_fail);

    if (!g_keep_dir) {
        nftw(dir, rm_walk, 16, FTW_DEPTH | FTW_PHYS);
    }

    if (g_hard_fail) {
        return 1;
    }
    return 0;
}
