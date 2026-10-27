#ifndef PF_TYPE_H
#define PF_TYPE_H

#include "lvgl.h"

/* Sub-pixel pen for our fmt_txt fonts. Advances and kerning stay in 1/16 px
   and round once, at glyph placement: x + ((pen_q4 + 8) >> 4). */

void pf_type_begin(void);
int32_t pf_type_adv_q4(const lv_font_t *font, uint32_t cp, uint32_t next);
int32_t pf_type_width_q4(const lv_font_t *font, const char *text);
int pf_type_width_px(const lv_font_t *font, const char *text);

/* Ink relative to the baseline. top is negative above it. bottom is the
   exclusive edge below it (0 when the line has no descender). advance is
   the one-round pen, the same value as pf_type_width_px. right is the
   exclusive bitmap edge. valid is 0 when there is no font or no text. */
typedef struct {
    int valid;
    int top;
    int bottom;
    int right;
    int advance;
} pf_type_metrics_t;

void pf_type_metrics(const lv_font_t *font, const char *text, pf_type_metrics_t *out);

/* Draw one line now, on its own object, so later widgets cover it.
   Missing glyphs draw '?' in miss_color. y is the line top. */
/* The line's object, or NULL when there is nothing to draw. */
lv_obj_t *pf_type_add(lv_obj_t *scr, const lv_font_t *font, const char *text,
                      int x, int y, uint32_t color, uint32_t miss_color);
/* 1 when queue() can take this many more jobs and string bytes (each byte
   count includes the trailing NUL). 0 leaves the arena untouched. */
int pf_type_can_add(int jobs, int bytes);
/* Same, clipped to the rectangle (glyphs outside it are not painted). */
void pf_type_add_clip(lv_obj_t *scr, const lv_font_t *font, const char *text,
                      int x, int y, uint32_t color, uint32_t miss_color,
                      int cx, int cy, int cw, int ch);
void pf_type_flush(lv_obj_t *scr);

/* Linked into the screenshot binary. 0 when kerning and the one-round pen hold. */
int pf_type_self_test(void);

#ifdef PF_TEST
/* 0 when a codepoint run clamps at CP_N and a full arena or job table is dropped.
   Test builds only. The frame binary does not include this. */
int pf_type_bounds_test(void);
/* 1 when the current paint queued this substring. Settings rows are ink, not labels. */
int pf_type_has(const char *needle);
/* Each queued line's ink box (inclusive). cb returns non-zero to stop.
   Returns the number visited, or -1 when cb stops the walk. */
int pf_type_visit(int (*cb)(const char *text, int x1, int y1, int x2, int y2, void *ud),
                  void *ud);
#endif

#endif
