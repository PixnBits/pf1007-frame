#include "input.h"
#include "kbd.h"
#include "screen_names.h"
#include "specbits.h"

#include <stdio.h>
#include <string.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static void mark(int *have, unsigned char c) {
    if (c < 128) have[c] = 1;
}

static void test_keyboard(void) {
    pf_kbd_t k;
    pf_kbd_bounce_t b;
    pf_bksp_t r;
    char out[4];
    int have[128];
    int i;
    const char *letters = "qwertyuiopasdfghjklzxcvbnm";
    const char *plain = "1234567890.-";
    const char *extra = "[]`|";

    memset(&b, 0, sizeof b);
    memset(&r, 0, sizeof r);
    memset(have, 0, sizeof have);
    pf_kbd_init(&k);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    for (i = 0; letters[i]; i++) {
        char id[2] = {letters[i], 0};
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        CHECK(out[0] == letters[i]);
        mark(have, (unsigned char)out[0]);
        CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    }
    for (i = 0; letters[i]; i++) {
        char id[2] = {letters[i], 0};
        pf_kbd_init(&k);
        pf_kbd_shift(&k, 1000);
        CHECK(pf_kbd_layer(&k) == PF_KBD_UPPER);
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        CHECK(out[0] == letters[i] - 'a' + 'A');
        mark(have, (unsigned char)out[0]);
        CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    }
    pf_kbd_init(&k);
    pf_kbd_shift(&k, 1000);
    pf_kbd_shift(&k, 1200);
    CHECK(pf_kbd_layer(&k) == PF_KBD_CAPS);
    for (i = 0; letters[i]; i++) {
        char id[2] = {letters[i], 0};
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        CHECK(out[0] == letters[i] - 'a' + 'A');
        CHECK(pf_kbd_layer(&k) == PF_KBD_CAPS);
    }
    pf_kbd_shift(&k, 1300);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_shift(&k, 2000);
    CHECK(pf_kbd_layer(&k) == PF_KBD_UPPER);
    pf_kbd_shift(&k, 2500);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);

    pf_kbd_init(&k);
    pf_kbd_symbols(&k);
    CHECK(pf_kbd_layer(&k) == PF_KBD_SYMBOLS);
    for (i = 0; letters[i]; i++) {
        char id[2] = {letters[i], 0};
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        mark(have, (unsigned char)out[0]);
        CHECK(pf_kbd_layer(&k) == PF_KBD_SYMBOLS);
    }
    pf_kbd_shift(&k, 3000);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_symbols(&k);
    pf_kbd_symbols(&k);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_symbols(&k);
    pf_kbd_letters(&k);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_symbols(&k);
    CHECK(pf_kbd_commit(&k, ".", out, sizeof out) == 1);
    CHECK(out[0] == '[');
    CHECK(pf_kbd_commit(&k, "-", out, sizeof out) == 1);
    CHECK(out[0] == ']');
    for (i = 0; extra[i]; i++) {
        char id[2] = {extra[i], 0};
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        CHECK(out[0] == extra[i]);
        mark(have, (unsigned char)out[0]);
    }
    CHECK(strcmp(pf_kbd_wide_space(&k, 0, 372, 10), "`") == 0);
    CHECK(strcmp(pf_kbd_wide_space(&k, 0, 372, 130), " ") == 0);
    CHECK(strcmp(pf_kbd_wide_space(&k, 0, 372, 300), "|") == 0);
    CHECK(strcmp(pf_kbd_wide_space(&k, 0, 124, 10), " ") == 0);
    {
        int zx, zw, px, py, pw, ph;
        /* Landscape wide space is 392×372. Thirds are the symbols cells. */
        pf_kbd_zone_rect(392, 372, 392, &zx, &zw);
        CHECK(zx == 392 && zw == 124);
        pf_kbd_zone_rect(392, 372, 516, &zx, &zw);
        CHECK(zx == 516 && zw == 124);
        pf_kbd_zone_rect(392, 372, 700, &zx, &zw);
        CHECK(zx == 640 && zw == 124);
        pf_kbd_preview_rect(zx, 656, zw, &px, &py, &pw, &ph);
        CHECK(px == 624 && py == 532 && pw == 156 && ph == 120);
        /* Portrait wide space is 244×234. Pipe cell is 78 px. */
        pf_kbd_zone_rect(244, 234, 400, &zx, &zw);
        CHECK(zx == 400 && zw == 78);
        pf_kbd_preview_rect(zx, 1160, zw, &px, &py, &pw, &ph);
        CHECK(px == 384 && py == 1036 && pw == 110 && ph == 120);
        /* A normal key uses the same bubble relative to its own cell. */
        pf_kbd_preview_rect(392, 344, 124, &px, &py, &pw, &ph);
        CHECK(px == 376 && py == 220 && pw == 156 && ph == 120);
    }

    for (i = 0; plain[i]; i++) {
        char id[2] = {plain[i], 0};
        pf_kbd_init(&k);
        CHECK(pf_kbd_commit(&k, id, out, sizeof out) == 1);
        CHECK(out[0] == plain[i]);
        mark(have, (unsigned char)out[0]);
    }
    pf_kbd_init(&k);
    CHECK(pf_kbd_commit(&k, "space", out, sizeof out) == 1);
    CHECK(out[0] == ' ');
    mark(have, ' ');
    CHECK(strcmp(pf_kbd_face(&k, "space"), " ") == 0);
    CHECK(pf_kbd_face(&k, "Connect") == NULL);
    CHECK(pf_kbd_face(&k, "symbols") == NULL);

    for (i = 33; i < 127; i++) CHECK(have[i] == 1);
    CHECK(have[' '] == 1);

    CHECK(pf_kbd_bounce_ok(&b, "key.q", 0) == 1);
    CHECK(pf_kbd_bounce_ok(&b, "key.q", 39) == 0);
    CHECK(pf_kbd_bounce_ok(&b, "key.q", 40) == 1);
    CHECK(pf_kbd_bounce_ok(&b, "key.w", 40) == 1);

    CHECK(pf_bksp_down(&r, 1000) == 1);
    CHECK(pf_bksp_poll(&r, 1499) == 0);
    CHECK(pf_bksp_poll(&r, 1500) == 1);
    CHECK(pf_bksp_poll(&r, 1579) == 0);
    CHECK(pf_bksp_poll(&r, 1580) == 1);
    CHECK(pf_bksp_poll(&r, 1740) == 2);
    pf_bksp_up(&r);
    CHECK(pf_bksp_poll(&r, 5000) == 0);
    CHECK(pf_caret_x(100, 40) == 142);
    CHECK(pf_field_max_len("03-wifi-password", 0) == 63);
    CHECK(pf_field_max_len("06k-synology-keyboard", 0) == 256);
    CHECK(pf_field_max_len("06kp-synology-password", 0) == 64);
    CHECK(pf_action_is_off("03-wifi-password", 0, "short") == 1);
    CHECK(pf_action_is_off("03-wifi-password", 0, "home-wifi!") == 0);
    CHECK(pf_action_is_off("06k-synology-keyboard", 0, "") == 1);
    CHECK(pf_action_is_off("06k-synology-keyboard", 0, "https://") == 1);
    CHECK(pf_action_is_off("06k-synology-keyboard", 0, "https://share1") == 0);
}

static void test_wait(void) {
    pf_power_t p;
    CHECK(pf_loop_wait_ms(0, 40) == 0);
    CHECK(pf_loop_wait_ms(40, 0) == 0);
    CHECK(pf_loop_wait_ms(UINT32_MAX, UINT32_MAX) == UINT32_MAX);
    CHECK(pf_loop_wait_ms(UINT32_MAX, 12) == 12);
    CHECK(pf_loop_wait_ms(12, UINT32_MAX) == 12);
    CHECK(pf_loop_wait_ms(30, 12) == 12);
    CHECK(pf_loop_wait_ms(8, 12) == 8);
    pf_power_init(&p);
    CHECK(pf_power_next_ms(&p, 1000) == UINT32_MAX);
    p.down = 1;
    p.t_down = 1000;
    CHECK(pf_power_next_ms(&p, 1000) == 1500);
    CHECK(pf_power_next_ms(&p, 2500) == 0);
    p.long_fired = 1;
    CHECK(pf_power_next_ms(&p, 1000) == UINT32_MAX);
}

static void test_screens(void) {
    FILE *f;
    char line[256];
    char ids[80][64];
    int n = 0;
    int i;
    pf_cli_t o;
    char *list_av[] = {"pf", "--list-screens"};
    char *ok_av[] = {"pf", "--screen", "03-wifi-password", "--config-dir", "out/sim-config"};
    char *bad_av[] = {"pf", "--screen", "no-such"};
    char *miss_av[] = {"pf", "--screen"};
    char *unk_av[] = {"pf", "--nope"};

    f = fopen("src/layout.json", "r");
    CHECK(f != NULL);
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *q = strchr(line, '"');
        char *at;
        size_t len;
        if (!q || q != line) continue;
        at = strstr(q, "@landscape\"");
        if (!at) continue;
        len = (size_t)(at - (q + 1));
        if (len == 0 || len >= sizeof ids[0]) continue;
        if (n >= 80) {
            n = 81;
            break;
        }
        memcpy(ids[n], q + 1, len);
        ids[n][len] = 0;
        n++;
    }
    fclose(f);
    CHECK(n == pf_screen_count());
    CHECK(n == 68);
    for (i = 0; i < n; i++) CHECK(strcmp(pf_screen_name(i), ids[i]) == 0);
    CHECK(pf_screen_find("03-wifi-password") >= 0);
    CHECK(pf_screen_find("20t-tap-controls") >= 0);
    CHECK(pf_screen_find("20x-sample-photos") >= 0);
    CHECK(pf_screen_find("20x-sample-photos-bar") >= 0);
    CHECK(pf_screen_find("02-wifi-list-looking") >= 0);
    CHECK(pf_screen_find("31-settings-slideshow") >= 0);
    CHECK(pf_screen_find("missing") < 0);
    CHECK(pf_screen_find("06g-google-link") < 0);
    CHECK(pf_screen_find("06-add-source") < 0);
    CHECK(pf_screen_find("06a-synology-form") >= 0);
    CHECK(pf_screen_find("06kp-synology-password") >= 0);
    CHECK(pf_screen_find("06tm-clock-closed") >= 0);

    CHECK(pf_cli_parse(2, list_av, &o) == 0 && o.list == 1 && o.screen == NULL);
    CHECK(pf_cli_parse(5, ok_av, &o) == 0);
    CHECK(o.screen && strcmp(o.screen, "03-wifi-password") == 0);
    CHECK(o.config_dir && strcmp(o.config_dir, "out/sim-config") == 0);
    CHECK(pf_cli_parse(3, bad_av, &o) == 1);
    CHECK(o.error && strcmp(o.error, "unknown screen") == 0);
    CHECK(pf_cli_parse(2, miss_av, &o) == 1);
    CHECK(o.error && strcmp(o.error, "missing screen name") == 0);
    CHECK(pf_cli_parse(2, unk_av, &o) == 1);
    CHECK(o.error && strcmp(o.error, "unknown argument") == 0);
    {
        char *photo_av[] = {"pf", "--photo-dir", "/tmp/pics", "--screen", "20-slideshow"};
        char *miss_photo[] = {"pf", "--photo-dir"};
        CHECK(pf_cli_parse(5, photo_av, &o) == 0);
        CHECK(o.photo_dir && strcmp(o.photo_dir, "/tmp/pics") == 0);
        CHECK(o.screen && strcmp(o.screen, "20-slideshow") == 0);
        CHECK(pf_cli_parse(2, miss_photo, &o) == 1);
        CHECK(o.error && strcmp(o.error, "missing photo dir") == 0);
    }
    {
        char *up[] = {"pf", "--screen", "03-wifi-password-upper"};
        char *caps[] = {"pf", "--screen", "03-wifi-password-caps"};
        CHECK(pf_cli_parse(3, up, &o) == 0);
        CHECK(o.screen && strcmp(o.screen, "03-wifi-password-upper") == 0);
        CHECK(pf_cli_parse(3, caps, &o) == 0);
        CHECK(o.screen && strcmp(o.screen, "03-wifi-password-caps") == 0);
    }
}

static void test_v631(void) {
    pf_hold_t *h;
    int cx, cy, tx, caret, ell;
    CHECK(pf_hold_fill_px(536, 0, 3000) == 80);
    CHECK(pf_hold_fill_px(536, 1500, 3000) == 308);
    CHECK(pf_hold_fill_px(536, 3000, 3000) == 536);
    CHECK(pf_hold_panel_x(1280) == 340);
    CHECK(pf_hold_panel_x(800) == 100);
    CHECK(pf_hold_panel_y(600, 800) == 24);
    CHECK(pf_hold_panel_y(200, 800) == 624);
    CHECK(pf_hold_panel_y(900, 1280) == 24);
    CHECK(pf_dots_frame(0) == 0);
    CHECK(pf_dots_frame(499) == 0);
    CHECK(pf_dots_frame(500) == 1);
    CHECK(pf_dots_frame(1000) == 2);
    CHECK(pf_dots_frame(1500) == 0);
    CHECK(pf_dots_frame(-1) == 0);
    CHECK(pf_erase_note(0, 0, 0) == NULL);
    CHECK(pf_erase_note(1, 0, 1) &&
          strcmp(pf_erase_note(1, 0, 1), "Everything is erased, including photos.") == 0);
    CHECK(pf_erase_note(1, 1, 1) &&
          strcmp(pf_erase_note(1, 1, 1), "Sources must be added again.") == 0);
    CHECK(pf_erase_note(0, 0, 1) && strstr(pf_erase_note(0, 0, 1), "Sources must be added again."));
    CHECK(pf_erase_note(0, 1, 1) && pf_erase_note(0, 1, 1)[0] == 0);
    pf_caret_place(100, 40, 100, 400, &tx, &caret, &ell);
    CHECK(ell == 0 && tx == 100 && caret == 142);
    pf_caret_place(100, 500, 100, 200, &tx, &caret, &ell);
    CHECK(ell == 1 && tx == 100 + 200 - 8 - 500);
    CHECK(caret <= 100 + 200 - 3);
    CHECK(caret == 100 + 200 - 3);
    h = pf_hold_new(3000, 150, 40);
    CHECK(h != NULL);
    CHECK(pf_hold_event(h, 0, 1, 640, 600, 1) == PF_HOLD_IDLE);
    CHECK(pf_hold_event(h, 10, 2, 640, 600, 1) == PF_HOLD_ACTIVE);
    pf_hold_centroid(h, &cx, &cy);
    CHECK(cx == 640 && cy == 600);
    CHECK(pf_hold_is_active(h) == 1);
    pf_hold_free(h);
}

static void test_btn_hold(void) {
    pf_btn_hold_t *b = pf_btn_hold_new(2000);
    pf_btn_state_t st;
    CHECK(b != NULL);
    CHECK(pf_hold_fill_px(672, 0, 2000) == 101);
    CHECK(pf_hold_fill_px(672, 2000, 2000) == 672);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 672, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_fill_px(b, 0) == 101);
    CHECK(pf_btn_hold_permille(b, 0) == 150);
    CHECK(pf_btn_hold_poll(b, 1999) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_poll(b, 2000) == PF_BTN_FIRED);
    CHECK(pf_btn_hold_poll(b, 2001) == PF_BTN_DONE);
    CHECK(pf_btn_hold_poll(b, 4000) == PF_BTN_DONE);

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 400) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_poll(b, 400) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_poll(b, 551) == PF_BTN_SHORT);
    CHECK(!pf_btn_hold_active(b));

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 100) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_down(b, 220, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_active(b));
    CHECK(pf_btn_hold_poll(b, 2000) == PF_BTN_FIRED);

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 100) == PF_BTN_ACTIVE);
    st = pf_btn_hold_down(b, 301, 10, 10, 0, 0, 100, 96);
    CHECK(st == PF_BTN_SHORT);
    CHECK(!pf_btn_hold_active(b));

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 600) == PF_BTN_ACTIVE);
    st = pf_btn_hold_down(b, 801, 10, 10, 0, 0, 100, 96);
    CHECK(st == PF_BTN_CANCEL);
    CHECK(!pf_btn_hold_active(b));

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 100) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_down(b, 120, 200, 0, 0, 0, 100, 96) == PF_BTN_CANCEL);

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 10, 10, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_move(b, 10, 120, 0) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_move(b, 20, 130, 0) == PF_BTN_CANCEL);
    CHECK(!pf_btn_hold_active(b));

    pf_btn_hold_reset(b);
    CHECK(pf_btn_hold_down(b, 0, 50, 50, 0, 0, 100, 96) == PF_BTN_ACTIVE);
    CHECK(pf_btn_hold_up(b, 2000) == PF_BTN_FIRED);
    CHECK(pf_btn_hold_poll(b, 2000) == PF_BTN_DONE);
    pf_btn_hold_free(b);
}

void test_follow(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_keyboard();
    test_wait();
    test_screens();
    test_btn_hold();
    test_v631();
}
