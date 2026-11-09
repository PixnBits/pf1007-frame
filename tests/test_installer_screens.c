#include "screens.h"
#include "pngwrite.h"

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
static int g_xfail_n;
static int g_pass_n;
static int g_unexpected_pass;
static int g_keep_dir;

static const char *const k_screen_ids[] = {
    "error", "consent-1", "consent-2", "notnow", "unavailable"
};

static const char *const k_tokens[] = {
    "SCREEN", "BUTTON", "QUESTION", "RISK"
};

struct xfail {
    const char *id;
    const char *rot;
    const char *check;
};

/* Current draw is the baseline. These must fail until the redesign. */
static const struct xfail k_xfail[] = {
    { "consent-1", "*", "one-screen" },
    { "consent-2", "*", "one-screen" },
    { "*", "*", "no-tags" },
    { "error", "r90", "bounds" },
    { "consent-1", "*", "bounds" },
    { "consent-2", "*", "bounds" },
    { "notnow", "r90", "bounds" },
    { "unavailable", "r90", "bounds" },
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

static void new_screen(void)
{
    lv_obj_t *old = lv_screen_active();
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0xf7f4ee), 0);
    lv_screen_load(scr);
    if (old && old != scr) {
        lv_obj_delete(old);
    }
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

static int is_xfail(const char *id, const char *rot, const char *check)
{
    size_t i;
    for (i = 0; i < sizeof k_xfail / sizeof k_xfail[0]; i++) {
        const struct xfail *x = &k_xfail[i];
        if (strcmp(x->check, check) != 0) {
            continue;
        }
        if (strcmp(x->id, "*") != 0 && strcmp(x->id, id) != 0) {
            continue;
        }
        if (strcmp(x->rot, "*") != 0 && strcmp(x->rot, rot) != 0) {
            continue;
        }
        return 1;
    }
    return 0;
}

static void record(const char *id, const char *rot, const char *check, int passed,
    const char *detail)
{
    int x = is_xfail(id, rot, check);
    const char *d = (detail && detail[0]) ? detail : "";
    const char *sep = (d[0]) ? ": " : "";
    if (x && !passed) {
        printf("[expected-fail] %s-%s %s%s%s\n", id, rot, check, sep, d);
        g_xfail_n++;
    } else if (x && passed) {
        printf("[unexpected-pass] %s-%s %s\n", id, rot, check);
        g_unexpected_pass++;
    } else if (!passed) {
        printf("[fail] %s-%s %s%s%s\n", id, rot, check, sep, d);
        g_hard_fail++;
    } else {
        printf("[hard-pass] %s-%s %s\n", id, rot, check);
        g_pass_n++;
    }
}

static int has_screen_id(const char *text, const char *id)
{
    const char *p = text;
    size_t n;
    if (!text || !id) {
        return 0;
    }
    n = strlen(id);
    while (p && *p) {
        if (strncmp(p, "SCREEN ", 7) == 0) {
            const char *s = p + 7;
            if (strncmp(s, id, n) == 0
                && (s[n] == 0 || s[n] == '\n' || s[n] == ' ')) {
                return 1;
            }
        }
        p = strchr(p, '\n');
        if (p) {
            p++;
        }
    }
    return 0;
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

struct id_seen {
    int seen[5];
};

static void count_id(const char *text, void *ud)
{
    struct id_seen *c = ud;
    int i;
    for (i = 0; i < 5; i++) {
        if (has_screen_id(text, k_screen_ids[i])) {
            c->seen[i] = 1;
        }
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
};

static int collect_boxes(lv_obj_t *scr, struct box *boxes, int cap)
{
    uint32_t i, n = lv_obj_get_child_count(scr);
    int nb = 0;
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        const char *lab;
        if (!c || lv_obj_is_hidden(c)) {
            continue;
        }
        if (lv_obj_check_type(c, &lv_label_class)) {
            if (nb < cap) {
                lv_obj_get_coords(c, &boxes[nb].a);
                boxes[nb].kind = "label";
                boxes[nb].text = lv_label_get_text(c);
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
                nb++;
            }
        }
    }
    return nb;
}

static int areas_overlap(const lv_area_t *a, const lv_area_t *b)
{
    return !(a->x2 < b->x1 || b->x2 < a->x1 || a->y2 < b->y1 || b->y2 < a->y1);
}

static lv_obj_t *find_button(lv_obj_t *scr, const char *name)
{
    uint32_t i, n = lv_obj_get_child_count(scr);
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        const char *t = child_label_text(c);
        if (t && strcmp(t, name) == 0) {
            return c;
        }
    }
    return NULL;
}

static int install_focused(lv_obj_t *scr)
{
    lv_obj_t *inst = find_button(scr, "Install");
    lv_group_t *g;
    if (!inst) {
        return 0;
    }
    if (lv_obj_has_state(inst, LV_STATE_FOCUSED)
        || lv_obj_has_state(inst, LV_STATE_FOCUS_KEY)
        || lv_obj_has_state(inst, LV_STATE_CHECKED)) {
        return 1;
    }
    g = lv_obj_get_group(inst);
    if (!g) {
        g = lv_group_get_default();
    }
    if (g && lv_group_get_focused(g) == inst) {
        return 1;
    }
    return 0;
}

static void check_one_screen(const char *id, const char *rot)
{
    struct id_seen s;
    int n = 0, i;
    char detail[128];
    memset(&s, 0, sizeof s);
    walk_labels(lv_screen_active(), count_id, &s);
    for (i = 0; i < 5; i++) {
        n += s.seen[i];
    }
    detail[0] = 0;
    if (n != 1) {
        snprintf(detail, sizeof detail, "%d SCREEN ids visible", n);
    }
    record(id, rot, "one-screen", n == 1, detail);
}

static void check_no_tags(const char *id, const char *rot)
{
    struct tok_seen t;
    memset(&t, 0, sizeof t);
    walk_labels(lv_screen_active(), count_tok, &t);
    record(id, rot, "no-tags", !t.any, t.found);
}

static void box_name(const struct box *b, char *buf, size_t n)
{
    int i;
    if (b->kind && strcmp(b->kind, "button") == 0 && b->text) {
        snprintf(buf, n, "%s", b->text);
        return;
    }
    if (b->text) {
        for (i = 0; i < 5; i++) {
            if (has_screen_id(b->text, k_screen_ids[i])) {
                snprintf(buf, n, "%s", k_screen_ids[i]);
                return;
            }
        }
    }
    snprintf(buf, n, "%s", b->kind ? b->kind : "?");
}

static void check_bounds(const char *id, const char *rot, int w, int h)
{
    struct box boxes[32];
    int n = collect_boxes(lv_screen_active(), boxes, 32);
    char detail[512];
    int i, j, ok = 1;
    detail[0] = 0;
    for (i = 0; i < n; i++) {
        lv_area_t *a = &boxes[i].a;
        char name[32];
        if (a->x1 < 0 || a->y1 < 0 || a->x2 >= w || a->y2 >= h) {
            ok = 0;
            box_name(&boxes[i], name, sizeof name);
            snprintf(detail + strlen(detail), sizeof detail - strlen(detail),
                "%s%s [%d,%d]-[%d,%d] outside %dx%d",
                detail[0] ? "; " : "", name,
                (int)a->x1, (int)a->y1, (int)a->x2, (int)a->y2, w, h);
        }
    }
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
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
    record(id, rot, "bounds", ok, detail);
}

static void check_install_focus(const char *id, const char *rot)
{
    int bad = install_focused(lv_screen_active());
    record(id, rot, "install-focus", !bad,
        bad ? "Install is focused/checked" : "");
}

static void assert_all(const char *id, const char *rot, int w, int h)
{
    check_one_screen(id, rot);
    check_no_tags(id, rot);
    check_bounds(id, rot, w, h);
    check_install_focus(id, rot);
}

static void draw_error_fix(void)
{
    pf_installer_draw_error("E-01", "the eMMC is not visible",
        "sysfs has no mmcblk2", "refit the SD card and try again");
}

static void draw_consent_fix(void)
{
    pf_installer_draw_consent("aabbccddeeff", "7.2 GiB", "OK",
        "Install PF1007 on the frame's internal storage? This permanently "
        "replaces the original software (it can only come back from the "
        "backup on this card). Afterwards the frame starts without the card; "
        "keep the card as your backup and recovery card.",
        "Your frame stays recoverable with this SD card if anything goes wrong.");
}

static void draw_notnow_fix(void)
{
    char text[512];
    pf_installer_notnow_text(text, sizeof(text));
    pf_installer_draw_text(text);
}

static void draw_unavailable_fix(void)
{
    char text[512];
    pf_installer_unavailable_text(text, sizeof(text));
    pf_installer_draw_text(text);
}

static int label_is_screen(lv_obj_t *obj, const char *id)
{
    const char *t;
    if (!obj || !lv_obj_check_type(obj, &lv_label_class)) {
        return 0;
    }
    t = lv_label_get_text(obj);
    return t && has_screen_id(t, id);
}

static void set_hidden(lv_obj_t *obj, int hide)
{
    if (!obj) {
        return;
    }
    lv_obj_set_hidden(obj, hide);
}

static void isolate_consent(lv_obj_t *scr, int keep)
{
    uint32_t i, n = lv_obj_get_child_count(scr);
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        const char *bt;
        if (label_is_screen(c, "consent-1")) {
            set_hidden(c, keep != 1);
            continue;
        }
        if (label_is_screen(c, "consent-2")) {
            set_hidden(c, keep != 2);
            continue;
        }
        bt = child_label_text(c);
        if (bt && strcmp(bt, "Next") == 0) {
            set_hidden(c, keep != 1);
        }
        if (bt && (strcmp(bt, "Install") == 0 || strcmp(bt, "Not now") == 0)) {
            set_hidden(c, keep != 2);
        }
    }
}

static void unhide_children(lv_obj_t *scr)
{
    uint32_t i, n = lv_obj_get_child_count(scr);
    for (i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);
        lv_obj_set_hidden(c, false);
    }
}

static int shot_path(char *dst, size_t n, const char *dir, const char *id,
    const char *rot)
{
    int wr = snprintf(dst, n, "%s/%s-%s.png", dir, id, rot);
    if (wr < 0 || (size_t)wr >= n) {
        return -1;
    }
    return 0;
}

static int run_simple(const char *dir, const char *id, const char *rot, int w, int h,
    void (*draw)(void))
{
    char path[512];
    if (ensure(w, h) != 0) {
        fprintf(stderr, "display %dx%d failed\n", w, h);
        return -1;
    }
    new_screen();
    draw();
    refresh();
    assert_all(id, rot, w, h);
    if (shot_path(path, sizeof path, dir, id, rot) != 0) {
        return -1;
    }
    return shoot(path);
}

static int run_consent(const char *dir, const char *rot, int w, int h)
{
    char path[512];
    lv_obj_t *scr;
    if (ensure(w, h) != 0) {
        fprintf(stderr, "display %dx%d failed\n", w, h);
        return -1;
    }
    new_screen();
    draw_consent_fix();
    refresh();
    /* Production tree: both consent layers. Assertions apply to both ids. */
    assert_all("consent-1", rot, w, h);
    assert_all("consent-2", rot, w, h);
    if (shot_path(path, sizeof path, dir, "consent", rot) != 0) {
        return -1;
    }
    if (shoot(path) != 0) {
        return -1;
    }
    scr = lv_screen_active();
    isolate_consent(scr, 1);
    refresh();
    if (shot_path(path, sizeof path, dir, "consent-1", rot) != 0) {
        return -1;
    }
    if (shoot(path) != 0) {
        return -1;
    }
    unhide_children(scr);
    isolate_consent(scr, 2);
    refresh();
    if (shot_path(path, sizeof path, dir, "consent-2", rot) != 0) {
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

int main(int argc, char **argv)
{
    char dirbuf[512];
    const char *dir;
    int i;
    struct {
        const char *rot;
        int w, h;
    } orients[2] = {
        { "r0", 1280, 800 },
        { "r90", 800, 1280 },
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

    for (i = 0; i < 2; i++) {
        const char *rot = orients[i].rot;
        int w = orients[i].w;
        int h = orients[i].h;
        if (run_simple(dir, "error", rot, w, h, draw_error_fix) != 0) {
            return 1;
        }
        if (run_consent(dir, rot, w, h) != 0) {
            return 1;
        }
        if (run_simple(dir, "notnow", rot, w, h, draw_notnow_fix) != 0) {
            return 1;
        }
        if (run_simple(dir, "unavailable", rot, w, h, draw_unavailable_fix) != 0) {
            return 1;
        }
    }

    printf("shots dir %s\n", dir);
    printf("assertion summary: hard-pass=%d expected-fail=%d unexpected-pass=%d fail=%d\n",
        g_pass_n, g_xfail_n, g_unexpected_pass, g_hard_fail);

    if (!g_keep_dir) {
        nftw(dir, rm_walk, 16, FTW_DEPTH | FTW_PHYS);
    }

    if (g_hard_fail || g_unexpected_pass) {
        return 1;
    }
    return 0;
}
