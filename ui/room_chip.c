#include "room_chip.h"

#include "fonts.h"
#include "layout_gen.h"
#include "type.h"

#include <stdio.h>
#include <string.h>

#define PF_ROOM_PV 24
#define PF_ROOM_PH 32
#define PF_ROOM_IC 64
#define PF_ROOM_GAP 24
#define PF_ROOM_PITCH 104
#define PF_ROOM_SEG 40

typedef struct {
    int n;
    int style[PF_ROOM_SEGS];
    char text[PF_ROOM_SEGS][PF_ROOM_TEXT];
} work_line_t;

static const char *ellip = "\xe2\x80\xa6";

static void copy_text(char *dst, const char *src) {
    if (!src) src = "";
    snprintf(dst, PF_ROOM_TEXT, "%s", src);
}

static int seg_px(int style, const char *text) {
    const lv_font_t *font = pf_font_for_style(style);
    if (!font || !text || !text[0]) return 0;
    return pf_type_width_px(font, text);
}

static int line_px(const work_line_t *ln) {
    int w = 0;
    int i;
    if (!ln) return 0;
    for (i = 0; i < ln->n; i++) {
        if (i) w += PF_ROOM_SEG;
        w += seg_px(ln->style[i], ln->text[i]);
    }
    return w;
}

static int content_px(const work_line_t *ls, int n) {
    int m = 0;
    int i;
    for (i = 0; i < n; i++) {
        int w = line_px(&ls[i]);
        if (w > m) m = w;
    }
    return m;
}

static int panel_w(const work_line_t *ls, int n, int has_icon) {
    int extra = has_icon ? (PF_ROOM_IC + PF_ROOM_GAP) : 0;
    return content_px(ls, n) + extra + 2 * PF_ROOM_PH;
}

static int drop_dates(work_line_t *ls, int n) {
    int i, w = 0;
    for (i = 0; i < n; i++) {
        int j, k = 0;
        for (j = 0; j < ls[i].n; j++) {
            if (ls[i].style[j] == PF_STYLE_ROOM_2) continue;
            if (k != j) {
                ls[i].style[k] = ls[i].style[j];
                memcpy(ls[i].text[k], ls[i].text[j], PF_ROOM_TEXT);
            }
            k++;
        }
        ls[i].n = k;
        if (k <= 0) continue;
        if (w != i) ls[w] = ls[i];
        w++;
    }
    return w;
}

/* Shorten s so it fits max_px, ending in "…". */
static void fit_seg(char *s, int style, int max_px) {
    const lv_font_t *font = pf_font_for_style(style);
    char trial[PF_ROOM_TEXT];
    int n;
    if (!font || !s) return;
    if (max_px < 1) {
        snprintf(s, PF_ROOM_TEXT, "%s", ellip);
        return;
    }
    if (pf_type_width_px(font, s) <= max_px) return;
    n = (int)strlen(s);
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        if (n + 4 >= PF_ROOM_TEXT) continue;
        memcpy(trial, s, (size_t)n);
        memcpy(trial + n, ellip, 3);
        trial[n + 3] = 0;
        if (pf_type_width_px(font, trial) <= max_px) {
            memcpy(s, trial, (size_t)n + 4);
            return;
        }
    }
    snprintf(s, PF_ROOM_TEXT, "%s", ellip);
}

static int seg_budget(const work_line_t *ln, int seg, int max_line) {
    int i, used = 0;
    for (i = 0; i < ln->n; i++) {
        if (i) used += PF_ROOM_SEG;
        if (i == seg) continue;
        used += seg_px(ln->style[i], ln->text[i]);
    }
    return max_line - used;
}

static void ellipsize(work_line_t *ls, int n, int has_icon, int cap) {
    int max_line = cap - 2 * PF_ROOM_PH - (has_icon ? (PF_ROOM_IC + PF_ROOM_GAP) : 0);
    int guard = 12;
    if (max_line < 1) max_line = 1;
    while (panel_w(ls, n, has_icon) > cap && guard-- > 0) {
        int i, shrunk = 0;
        for (i = 0; i < n; i++) {
            int seg;
            int before;
            if (ls[i].n < 1 || line_px(&ls[i]) <= max_line) continue;
            seg = ls[i].n - 1;
            before = (int)strlen(ls[i].text[seg]);
            fit_seg(ls[i].text[seg], ls[i].style[seg], seg_budget(&ls[i], seg, max_line));
            if ((int)strlen(ls[i].text[seg]) != before) shrunk = 1;
            else if (strcmp(ls[i].text[seg], ellip) != 0) {
                snprintf(ls[i].text[seg], PF_ROOM_TEXT, "%s", ellip);
                shrunk = 1;
            }
        }
        if (!shrunk) break;
    }
}

static void ink_sample(int style, const char *sample, int *top, int *bot) {
    pf_type_metrics_t m;
    const lv_font_t *font = pf_font_for_style(style);
    if (!font) return;
    pf_type_metrics(font, sample, &m);
    if (!m.valid) return;
    if (m.top < *top) *top = m.top;
    if (m.bottom > *bot) *bot = m.bottom;
}

static void line_ink(const work_line_t *ln, int *top, int *bot) {
    int i;
    int any = 0;
    int t = 0, b = 0;
    for (i = 0; i < ln->n; i++) {
        pf_type_metrics_t m;
        const lv_font_t *font;
        if (!ln->text[i][0]) continue;
        font = pf_font_for_style(ln->style[i]);
        if (!font) continue;
        pf_type_metrics(font, ln->text[i], &m);
        if (!m.valid) continue;
        if (!any || m.top < t) t = m.top;
        if (!any || m.bottom > b) b = m.bottom;
        any = 1;
    }
    if (!any) return;
    if (t < *top) *top = t;
    if (b > *bot) *bot = b;
}

int pf_room_chip_fit(int x0, int yb, int cap, int has_icon, int reserve,
                     const pf_room_line_t *lines, int nlines, pf_room_geom_t *out) {
    work_line_t ls[PF_ROOM_LINES];
    int n = 0;
    int i, j;
    int top = 0, bot = 0;
    int block, ch, tw, extra;
    int y0, ty, tx;
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!lines || nlines < 1) return -1;
    if (nlines > PF_ROOM_LINES) nlines = PF_ROOM_LINES;
    if (cap < 1) cap = 1216;
    memset(ls, 0, sizeof ls);
    for (i = 0; i < nlines; i++) {
        int ns = lines[i].n;
        if (ns > PF_ROOM_SEGS) ns = PF_ROOM_SEGS;
        if (ns < 0) ns = 0;
        for (j = 0; j < ns; j++) {
            const char *t = lines[i].seg[j].text;
            if (!t || !t[0]) continue;
            ls[n].style[ls[n].n] = lines[i].seg[j].style;
            copy_text(ls[n].text[ls[n].n], t);
            ls[n].n++;
        }
        if (ls[n].n > 0) n++;
    }
    if (n < 1) return -1;
    if (panel_w(ls, n, has_icon) > cap) {
        n = drop_dates(ls, n);
        if (n < 1) return -1;
        if (panel_w(ls, n, has_icon) > cap) ellipsize(ls, n, has_icon, cap);
    }
    if (reserve) {
        int seen_room = 0, seen_room2 = 0, seen_other = 0;
        for (i = 0; i < n; i++) {
            for (j = 0; j < ls[i].n; j++) {
                if (ls[i].style[j] == PF_STYLE_ROOM) seen_room = 1;
                else if (ls[i].style[j] == PF_STYLE_ROOM_2) seen_room2 = 1;
                else seen_other = ls[i].style[j];
            }
        }
        if (seen_room) {
            ink_sample(PF_STYLE_ROOM, "Hbdhkl", &top, &bot);
            ink_sample(PF_STYLE_ROOM, "gjpqy", &top, &bot);
        }
        if (seen_room2) {
            ink_sample(PF_STYLE_ROOM_2, "Hbdhkl", &top, &bot);
            ink_sample(PF_STYLE_ROOM_2, "gjpqy", &top, &bot);
        }
        if (!seen_room && !seen_room2 && seen_other) {
            ink_sample(seen_other, "Hbdhkl", &top, &bot);
            ink_sample(seen_other, "gjpqy", &top, &bot);
        }
    } else {
        line_ink(&ls[0], &top, &bot);
        if (n > 1) {
            int lt = 0, lb = 0;
            line_ink(&ls[n - 1], &lt, &lb);
            if (lb > bot) bot = lb;
        }
    }
    if (bot < 0) bot = 0;
    block = -top + PF_ROOM_PITCH * (n - 1) + bot;
    if (block < 0) block = 0;
    ch = block;
    if (has_icon && ch < PF_ROOM_IC) ch = PF_ROOM_IC;
    extra = has_icon ? (PF_ROOM_IC + PF_ROOM_GAP) : 0;
    tw = content_px(ls, n);
    out->w = tw + extra + 2 * PF_ROOM_PH;
    out->h = ch + 2 * PF_ROOM_PV;
    out->x = x0;
    out->y = yb - out->h;
    out->nlines = n;
    out->has_icon = has_icon ? 1 : 0;
    y0 = out->y;
    ty = y0 + PF_ROOM_PV + (ch - block) / 2 - top;
    if (has_icon) {
        out->icon_x = x0 + PF_ROOM_PH;
        out->icon_y = y0 + PF_ROOM_PV + (ch - PF_ROOM_IC) / 2;
    }
    tx = x0 + PF_ROOM_PH + extra;
    for (i = 0; i < n; i++) {
        int x = tx;
        out->nseg[i] = ls[i].n;
        out->baseline[i] = ty + i * PF_ROOM_PITCH;
        for (j = 0; j < ls[i].n; j++) {
            out->seg_x[i][j] = x;
            out->style[i][j] = ls[i].style[j];
            memcpy(out->text[i][j], ls[i].text[j], PF_ROOM_TEXT);
            x += seg_px(ls[i].style[j], ls[i].text[j]) + PF_ROOM_SEG;
        }
    }
    return 0;
}
