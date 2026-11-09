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
static int g_pass_n;
static int g_keep_dir;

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

static void draw_space(void) { pf_installer_draw_progress("space"); }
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
static void draw_nn(void) { pf_installer_draw_notnow(); }
static void draw_un(void) { pf_installer_draw_unavailable(); }
static void draw_dn(void) { pf_installer_draw_done(); }

static int run_one(const char *dir, const char *id, void (*draw)(void))
{
    char path[512];
    int wr;
    if (ensure(1280, 800) != 0) {
        fprintf(stderr, "display 1280x800 failed\n");
        return -1;
    }
    draw();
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

int main(int argc, char **argv)
{
    char dirbuf[512];
    const char *dir;
    size_t i;
    struct {
        const char *id;
        void (*draw)(void);
    } shots[] = {
        { "01-progress-space", draw_space },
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
