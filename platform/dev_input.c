#ifndef PF_DEV_HOOK
#error "platform/dev_input.c is dev-build only (-DPF_DEV_HOOK). It is not part of make frame."
#endif

#include "dev_input.h"

#include "app.h"
#include "dev_hook.h"
#include "layout_gen.h"

#include <stdio.h>
#include <string.h>

static int (*g_pixel)(int x, int y);
static int g_phase;
static int g_sym;

void pf_dev_input_set_pixel(int (*pixel)(int x, int y)) { g_pixel = pixel; }

/* Placeholder screens (mockups pending, R13): 02o, 03n, 06z, and 11v borrow
   the nearest shipped layout. 37 borrows the Wi-Fi list. 38 borrows
   preferences. The screen id passed in stays the spec id. */
static const char *layout_screen(const char *id) {
    if (!id) return id;
    if (strcmp(id, "02o-open-network") == 0) return "04e-wifi-wrong-password";
    if (strcmp(id, "03n-network-name") == 0) return "03-wifi-password";
    if (strcmp(id, "06z-clock-unset") == 0) return "06tm-clock-closed";
    /* Placeholder: previous-version confirm uses 11's footer. */
    if (strcmp(id, "11v-previous-version") == 0) return "11-recovery-confirm";
    if (strncmp(id, "37", 2) == 0) return "02-wifi-list";
    if (strncmp(id, "38", 2) == 0) return "08-preferences";
    return id;
}

/* Used only when the spec id is absent on this layout. A real widget of the
   same name wins, so portrait 30's set.about is not sent to set.sources.
   done maps to continue only on the night screens (07 and 30 have done). */
static const char *fallback_id(const char *screen, const char *id) {
    if (!id) return NULL;
    if (strcmp(id, "set.about") == 0) return "set.sources";
    if (strcmp(id, "set.power") == 0) return "set.wifi";
    if (strcmp(id, "set.timezone") == 0) return "set.slideshow";
    if (strcmp(id, "timefmt[0]") == 0) return "set.screen";
    if (strcmp(id, "timefmt[1]") == 0) return "set.rotation";
    if (strcmp(id, "tz[4]") == 0) return "net[0]";
    if (strcmp(id, "tz.other") == 0) return "type-name";
    if (strcmp(id, "region[0]") == 0 || strcmp(id, "region[i]") == 0) return "net[0]";
    if (strcmp(id, "off.plus") == 0) return "interval.plus";
    if (strcmp(id, "off.minus") == 0) return "interval.minus";
    if (strcmp(id, "dark[1]") == 0) return "brightness[1]";
    if (strcmp(id, "prev.hold") == 0) return "rec.reset";
    if (strcmp(id, "done") == 0 && screen && strncmp(screen, "38", 2) == 0)
        return "continue";
    return NULL;
}

static const char *alias_hit(const char *id) {
    if (!id) return id;
    if (strcmp(id, "open.use") == 0) return "retry";
    if (strcmp(id, "open.back") == 0) return "back";
    return id;
}

static const pf_el_t *find_in(const pf_layout_t *L, const char *id) {
    int i;
    if (!L || !id) return NULL;
    for (i = 0; i < L->n; i++) {
        const char *nm = pf_str(L->els[i].name);
        if (nm && strcmp(nm, id) == 0) return &L->els[i];
    }
    return NULL;
}

static const pf_el_t *find_on(const char *screen, const char *id, int portrait) {
    const char *sid;
    const char *wid;
    const pf_layout_t *L;
    const pf_el_t *e;
    if (!screen || !id) return NULL;
    sid = layout_screen(screen);
    wid = alias_hit(id);
    L = pf_layout_get(sid, portrait ? 1 : 0);
    e = find_in(L, wid);
    /* A portrait layout can omit a control that the landscape one still has. */
    if (!e && portrait) e = find_in(pf_layout_get(sid, 0), wid);
    if (!e) {
        const char *fb = fallback_id(screen, id);
        if (fb) {
            e = find_in(L, fb);
            if (!e && portrait) e = find_in(pf_layout_get(sid, 0), fb);
        }
    }
    return e;
}

int pf_dev_input_xy(const char *id, int *x, int *y) {
    const char *screens[6];
    int n = 0;
    int i;
    const pf_el_t *e = NULL;
    int portrait;
    if (!id || !x || !y) return -1;
    portrait = pf_app_touch_portrait();
    screens[n++] = pf_app_test_screen();
    screens[n++] = pf_app_test_live();
    screens[n++] = "03-wifi-password";
    screens[n++] = "03-wifi-password-symbols";
    screens[n++] = "06k-synology-keyboard";
    screens[n++] = "06kp-synology-password";
    for (i = 0; i < n; i++) {
        e = find_on(screens[i], id, portrait);
        if (e) break;
    }
    if (!e) return -1;
    *x = (int)e->x + (int)e->w / 2;
    *y = (int)e->y + (int)e->h / 2;
    return 0;
}

int pf_dev_input_tap_id(const char *id) {
    int x, y;
    if (pf_dev_input_xy(id, &x, &y) != 0) return -1;
    if (!g_pixel) return -1;
    return g_pixel(x, y);
}

int pf_dev_input_key_name(char *dst, size_t cap, unsigned char c) {
    if (!dst || cap < 8) return -1;
    if (c == ' ') {
        snprintf(dst, cap, "key.space");
        return 0;
    }
    if (c == '.') {
        snprintf(dst, cap, "key..");
        return 0;
    }
    if (c == '-') {
        snprintf(dst, cap, "key.-");
        return 0;
    }
    if (c == '/') {
        snprintf(dst, cap, "key./");
        return 0;
    }
    if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        snprintf(dst, cap, "key.%c", c);
        return 0;
    }
    snprintf(dst, cap, "key.%c", c);
    return 0;
}

static int tap_key(const char *name) {
    if (pf_dev_input_tap_id(name) == 0) return 0;
    if (strcmp(name, "key.symbols") == 0) return -1;
    if (pf_dev_input_tap_id("key.symbols") != 0) return -1;
    return pf_dev_input_tap_id(name);
}

int pf_dev_input_step(void) {
    unsigned char c = 0;
    char name[32];
    if (!pf_dev_hook_text_peek(&c)) {
        g_phase = 0;
        g_sym = 0;
        return 0;
    }
    if (g_phase == 1) {
        pf_dev_input_key_name(name, sizeof name, c);
        (void)pf_dev_input_tap_id(name);
        pf_dev_hook_text_pop();
        g_phase = 0;
        g_sym = 0;
        return 1;
    }
    if (g_phase == 0 && c >= 'A' && c <= 'Z') {
        (void)pf_dev_input_tap_id("key.shift");
        g_phase = 1;
        return 1;
    }
    if (pf_dev_input_key_name(name, sizeof name, c) == 0 && pf_dev_input_tap_id(name) == 0) {
        pf_dev_hook_text_pop();
        g_phase = 0;
        g_sym = 0;
        return 1;
    }
    if (!g_sym && pf_dev_input_tap_id("key.symbols") == 0) {
        g_sym = 1;
        g_phase = 2;
        return 1;
    }
    pf_dev_hook_text_pop();
    g_phase = 0;
    g_sym = 0;
    return 1;
}

void pf_dev_input_text(const char *utf8) {
    const unsigned char *p;
    if (!utf8) return;
    for (p = (const unsigned char *)utf8; *p; p++) {
        char name[32];
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') {
            pf_dev_input_tap_id("key.shift");
            pf_dev_input_key_name(name, sizeof name, c);
            tap_key(name);
            continue;
        }
        if (pf_dev_input_key_name(name, sizeof name, c) == 0) tap_key(name);
    }
}
