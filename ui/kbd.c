#include "kbd.h"

#include <stdio.h>
#include <string.h>

void pf_kbd_init(pf_kbd_t *k) {
    if (!k) return;
    k->layer = PF_KBD_LOWER;
    k->last_shift_ms = 0;
    k->url = 0;
}

void pf_kbd_set_url(pf_kbd_t *k, int on) {
    if (!k) return;
    k->url = on ? 1 : 0;
    if (k->url && k->layer == PF_KBD_CAPS) {
        k->layer = PF_KBD_LOWER;
        k->last_shift_ms = 0;
    }
}

void pf_kbd_shift(pf_kbd_t *k, int64_t t_ms) {
    if (!k) return;
    if (k->layer == PF_KBD_SYMBOLS || k->layer == PF_KBD_CAPS) {
        k->layer = PF_KBD_LOWER;
        k->last_shift_ms = 0;
        return;
    }
    if (k->url && k->layer == PF_KBD_UPPER) {
        k->layer = PF_KBD_LOWER;
        k->last_shift_ms = 0;
        return;
    }
    if (k->layer == PF_KBD_UPPER) {
        if (t_ms - k->last_shift_ms <= 400) k->layer = PF_KBD_CAPS;
        else k->layer = PF_KBD_LOWER;
        return;
    }
    k->layer = PF_KBD_UPPER;
    k->last_shift_ms = t_ms;
}

void pf_kbd_symbols(pf_kbd_t *k) {
    if (!k) return;
    if (k->layer == PF_KBD_SYMBOLS) k->layer = PF_KBD_LOWER;
    else k->layer = PF_KBD_SYMBOLS;
}

void pf_kbd_letters(pf_kbd_t *k) {
    if (!k) return;
    k->layer = PF_KBD_LOWER;
    k->last_shift_ms = 0;
}

pf_kbd_layer_t pf_kbd_layer(const pf_kbd_t *k) {
    return k ? k->layer : PF_KBD_LOWER;
}

static int idx_in(const char *s, char c) {
    const char *p = strchr(s, c);
    return p ? (int)(p - s) : -1;
}

/* SPEC §3.8 symbols rows, mapped from the lower-case key that occupies the cell. */
static char sym_char(char c) {
    int i;
    i = idx_in("qwertyuiop", c);
    if (i >= 0) return "!@#$%^&*()"[i];
    i = idx_in("asdfghjkl", c);
    if (i >= 0) return "_+=/\\?:;'"[i];
    i = idx_in("zxcvbnm", c);
    if (i >= 0) return "\",<>{}~"[i];
    return c;
}

const char *pf_kbd_face(const pf_kbd_t *k, const char *id) {
    static char buf[8];
    char c;
    pf_kbd_layer_t layer;
    if (!k || !id || !id[0]) return NULL;
    if (strcmp(id, "space") == 0) return " ";
    if (strcmp(id, "dotcom") == 0) return k->url ? ".com" : NULL;
    if (id[1] != 0) return NULL;
    c = id[0];
    layer = k->layer;
    if (layer == PF_KBD_SYMBOLS && c >= 'a' && c <= 'z') c = sym_char(c);
    else if (layer == PF_KBD_SYMBOLS && c == '.' && !k->url) c = '[';
    else if (layer == PF_KBD_SYMBOLS && c == '-' && !k->url) c = ']';
    else if ((layer == PF_KBD_UPPER || layer == PF_KBD_CAPS) && c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    buf[0] = c;
    buf[1] = 0;
    return buf;
}

const char *pf_kbd_wide_space(const pf_kbd_t *k, int key_x, int key_w, int pointer_x) {
    int third;
    if (!k || k->layer != PF_KBD_SYMBOLS || key_w <= 200) return " ";
    if (key_w < 1) return " ";
    third = (pointer_x - key_x) * 3 / key_w;
    if (third <= 0) return "`";
    if (third == 1) return " ";
    return "|";
}

void pf_kbd_zone_rect(int key_x, int key_w, int pointer_x, int *zx, int *zw) {
    int third, cell;
    if (key_w < 1) key_w = 1;
    third = (pointer_x - key_x) * 3 / key_w;
    if (third < 0) third = 0;
    if (third > 2) third = 2;
    cell = key_w / 3;
    if (zx) *zx = key_x + third * cell;
    if (zw) *zw = (third == 2) ? key_w - 2 * cell : cell;
}

void pf_kbd_preview_rect(int cell_x, int key_y, int cell_w,
                         int *px, int *py, int *pw, int *ph) {
    if (px) *px = cell_x - 16;
    if (py) *py = key_y - 4 - 120;
    if (pw) *pw = cell_w + 32;
    if (ph) *ph = 120;
}

int pf_kbd_commit(pf_kbd_t *k, const char *id, char *out, size_t n) {
    const char *face;
    if (!out || n < 2) return 0;
    if (k && k->url && id && strcmp(id, "space") == 0) return 0;
    if (id && strcmp(id, "dotcom") == 0) return 0;
    face = pf_kbd_face(k, id);
    if (!face || !face[0]) return 0;
    out[0] = face[0];
    out[1] = 0;
    if (k && k->layer == PF_KBD_UPPER) k->layer = PF_KBD_LOWER;
    return 1;
}

int pf_kbd_commit_text(pf_kbd_t *k, const char *id, char *out, size_t n) {
    if (!out || n < 2) return 0;
    if (k && k->url && id && strcmp(id, "dotcom") == 0) {
        if (n < 5) return 0;
        memcpy(out, ".com", 5);
        if (k->layer == PF_KBD_UPPER) k->layer = PF_KBD_LOWER;
        return 4;
    }
    if (!pf_kbd_commit(k, id, out, n)) return 0;
    return 1;
}

int pf_field_put(char *dst, size_t cap, int maxn, const char *s) {
    size_t have, add;
    if (!dst || !s || cap == 0 || maxn < 0) return 0;
    have = strlen(dst);
    add = strlen(s);
    if (add == 0) return 0;
    if (have + add > (size_t)maxn || have + add + 1 > cap) return 0;
    memcpy(dst + have, s, add + 1);
    return (int)add;
}

int pf_kbd_bounce_ok(pf_kbd_bounce_t *b, const char *name, int64_t t_ms) {
    int i, slot = -1, oldest = 0;
    if (!b || !name) return 0;
    for (i = 0; i < 8; i++) {
        if (b->name[i][0] && strcmp(b->name[i], name) == 0) {
            if (t_ms - b->t[i] < 40) return 0;
            b->t[i] = t_ms;
            return 1;
        }
        if (!b->name[i][0] && slot < 0) slot = i;
        if (b->t[i] < b->t[oldest]) oldest = i;
    }
    if (slot < 0) slot = oldest;
    snprintf(b->name[slot], sizeof b->name[slot], "%s", name);
    b->t[slot] = t_ms;
    return 1;
}

int pf_bksp_down(pf_bksp_t *r, int64_t t_ms) {
    if (!r) return 0;
    r->down = 1;
    r->next = t_ms + 500;
    return 1;
}

int pf_bksp_poll(pf_bksp_t *r, int64_t t_ms) {
    int n = 0;
    if (!r || !r->down) return 0;
    while (t_ms >= r->next && n < 40) {
        n++;
        r->next += 80;
    }
    return n;
}

void pf_bksp_up(pf_bksp_t *r) {
    if (r) r->down = 0;
}

int pf_caret_x(int field_x, int advance_px) {
    return field_x + advance_px + 2;
}

static int link_blank(const char *text) {
    const char *p = text ? text : "";
    const char *end;
    while (*p == ' ' || *p == '\t') p++;
    end = p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) end--;
    if ((size_t)(end - p) == 0) return 1;
    if ((size_t)(end - p) == 8 && memcmp(p, "https://", 8) == 0) return 1;
    return 0;
}

int pf_field_max_len(const char *screen, int focus) {
    (void)focus;
    if (!screen) return 63;
    if (strcmp(screen, "03-wifi-password") == 0) return 63;
    if (strcmp(screen, "06k-synology-keyboard") == 0) return 256;
    if (strcmp(screen, "06kp-synology-password") == 0) return 64;
    return 63;
}

int pf_action_is_off(const char *screen, int focus, const char *text) {
    size_t n = text ? strlen(text) : 0;
    (void)focus;
    if (!screen) return 0;
    if (strcmp(screen, "03-wifi-password") == 0) return n < 8;
    if (strcmp(screen, "06k-synology-keyboard") == 0) return link_blank(text);
    if (strcmp(screen, "06a-synology-form") == 0 ||
        strcmp(screen, "06av-synology-link-invalid") == 0 ||
        strcmp(screen, "06aw-synology-wrong-password") == 0)
        return link_blank(text);
    return 0;
}
