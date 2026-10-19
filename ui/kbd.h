#ifndef PF_KBD_H
#define PF_KBD_H

#include <stddef.h>
#include <stdint.h>

/* SPEC §3.8 layers. No LVGL. Screenshots do not use this. */

typedef enum {
    PF_KBD_LOWER = 0,
    PF_KBD_UPPER = 1,
    PF_KBD_CAPS = 2,
    PF_KBD_SYMBOLS = 3
} pf_kbd_layer_t;

typedef struct {
    pf_kbd_layer_t layer;
    int64_t last_shift_ms;
    int url; /* 06k: one-shot shift, no space, '.' and '-' stay themselves */
} pf_kbd_t;

typedef struct {
    char name[8][24];
    int64_t t[8];
} pf_kbd_bounce_t;

typedef struct {
    int down;
    int64_t next;
} pf_bksp_t;

void pf_kbd_init(pf_kbd_t *k);
/* URL layer: shift does not lock caps, space does not commit. */
void pf_kbd_set_url(pf_kbd_t *k, int on);
/* Double-tap within 400 ms from one-shot upper locks caps. From symbols, the
   shift cell is "abc" and returns to lower. */
void pf_kbd_shift(pf_kbd_t *k, int64_t t_ms);
void pf_kbd_symbols(pf_kbd_t *k);
/* Both abc keys on the symbols layer return to lower. */
void pf_kbd_letters(pf_kbd_t *k);
pf_kbd_layer_t pf_kbd_layer(const pf_kbd_t *k);
/* Wide space key on the symbols layer: thirds are ` / space / |. Otherwise space. */
const char *pf_kbd_wide_space(const pf_kbd_t *k, int key_x, int key_w, int pointer_x);
/* Zone under pointer_x. Same integer split as pf_kbd_wide_space. Zone 2 keeps
   the remainder so 372 → 124 and 234 → 78. */
void pf_kbd_zone_rect(int key_x, int key_w, int pointer_x, int *zx, int *zw);
/* Preview bubble for one cell: x−16, y−4−120, w+32, h 120. */
void pf_kbd_preview_rect(int cell_x, int key_y, int cell_w,
                         int *px, int *py, int *pw, int *ph);

/* id is the layout key name with the "key." prefix removed ("q", ".", "space").
   The returned pointer is only valid until the next face/commit call. */
const char *pf_kbd_face(const pf_kbd_t *k, const char *id);
/* Writes one ASCII character. One-shot upper returns to lower. 0 if id is not
   a character key. */
int pf_kbd_commit(pf_kbd_t *k, const char *id, char *out, size_t n);
/* Byte count written. ".com" is all four bytes or nothing. 0 if refused. */
int pf_kbd_commit_text(pf_kbd_t *k, const char *id, char *out, size_t n);
/* Insert s only when the whole string fits in maxn and cap. */
int pf_field_put(char *dst, size_t cap, int maxn, const char *s);

/* 1 if this key may commit. A repeat inside 40 ms on the same key is dropped. */
int pf_kbd_bounce_ok(pf_kbd_bounce_t *b, const char *name, int64_t t_ms);

/* Down deletes once (the return is 1). Further deletes start at +500 ms, then
   every 80 ms. Poll returns how many extra deletes are due. */
int pf_bksp_down(pf_bksp_t *r, int64_t t_ms);
int pf_bksp_poll(pf_bksp_t *r, int64_t t_ms);
void pf_bksp_up(pf_bksp_t *r);

/* Caret sits 2 px after the advance of the field text. */
int pf_caret_x(int field_x, int advance_px);

int pf_field_max_len(const char *screen, int focus);
/* 1 when the action key is disabled: Wi-Fi password under 8, or an id under 1. */
int pf_action_is_off(const char *screen, int focus, const char *text);

#endif
