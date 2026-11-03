#ifndef PF_RENDER_H
#define PF_RENDER_H

#include "layout_gen.h"

typedef struct {
    const uint8_t *px;
    int w, h, stride;
} pf_photo_frame_t;

typedef struct pf_render_opts {
    int night;
    const char *(*text_for)(const pf_el_t *el, const char *layout_text, void *ud);
    void *text_ud;
    void (*on_click)(const pf_el_t *el, void *ud);
    void *click_ud;
    /* Return 0 and fill *out to draw a decoded photo. NULL keeps the flat stand-in. */
    int (*photo_for)(const pf_el_t *el, int portrait, pf_photo_frame_t *out, void *ud);
    void *photo_ud;
    /* Screenshot and --screen leave draw_touch at 0. The design PNGs do not paint it. */
    int draw_touch;
    int live_keys;
    int shift_filled;
    int symbols;
    int caret_live;
    /* 1 upper review, 2 caps review. 0 is the layout layer. */
    int review_case;
    /* Live busy dots. Screenshots leave this 0 and draw the all-accent glyph. */
    int dots_live;
    /* 20t while the show is paused draws the play glyph in tap.pause.icon.
       Screenshots and --screen leave this 0, so the layout pause icon stays. */
    int pause_is_play;
    /* Live two-finger Settings hold, drawn on the slideshow. Not screen 10. */
    int hold_live;
    int hold_x, hold_y;
    int hold_fill_px;
    /* NULL keeps "Keep holding for Settings". */
    const char *hold_title;
    const char *preview;
    int preview_x, preview_y, preview_w, preview_h;
    /* Pressed cell of the wide symbols space key. 0 width draws nothing. */
    int press_x, press_y, press_w, press_h;
    /* -1 keeps the layout value. */
    int (*hold_permille)(const pf_el_t *el, void *ud);
    int (*box_checked)(const pf_el_t *el, void *ud);
    /* 1 selected, 0 not, -1 use the layout. */
    int (*option_on)(const pf_el_t *el, void *ud);
    int (*hit_off)(const pf_el_t *el, void *ud);
    int (*icon_color)(const pf_el_t *el, void *ud);
    int (*action_off)(const pf_el_t *el, void *ud);
    /* 1 skips the element. NULL draws the layout, then pf_shot_hides.
       Screenshot opts leave this NULL. */
    int (*hide_el)(const pf_el_t *el, void *ud);
    /* -1 keeps the layout level, icon, or color. */
    int (*icon_level)(const pf_el_t *el, void *ud);
    int (*icon_id)(const pf_el_t *el, void *ud);
    int (*text_color)(const pf_el_t *el, void *ud);
    void (*on_press)(const pf_el_t *el, void *ud);
    void (*on_release)(const pf_el_t *el, void *ud);
    void (*on_cancel)(const pf_el_t *el, void *ud);
    /* Live Wi-Fi glyphs a slot's layout does not contain. Screenshots leave n at 0. */
    struct {
        int16_t x, y, w, h;
        uint8_t icon;
        uint8_t color;
    } wifi_mark[8];
    int wifi_mark_n;
    /* 0 keeps the layout progress aux. 1 draws progress_permille on 09. */
    int progress_override;
    int progress_permille;
} pf_render_opts_t;

/* Replace the active screen with this layout. opts NULL means night, no input. */
void pf_render_layout(const pf_layout_t *layout, const pf_render_opts_t *opt);
/* 1 when the live screen was updated in place and only the changed widgets
   were invalidated. 0 means the caller must pf_render_layout. */
int pf_render_patch(const pf_layout_t *layout, const pf_render_opts_t *opt);
void pf_render_blank(int w, int h);
void pf_render_kit(int w, int h);
/* Resize the live hold fill. No-op until a hold panel has been drawn. */
void pf_render_hold_fill(int fill_px);
/* Resize the live hold-button fill. No-op until that button has been drawn. */
void pf_render_btn_fill(int fill_px);
/* Swap the 20t pause/play glyph and flush only the 120x112 tap.pause rect.
   No-op until that control has been drawn. play 1 draws play, 0 draws pause. */
void pf_render_pause_play(int play);
/* 1 when the live screen is 20-slideshow, the photo widget is already up,
   and w/h match. Retargets the widget at px when the slot changed, then
   invalidates once. 0 means the caller must build the layout. */
int pf_render_same_photo(const uint8_t *px, int w, int h, int stride);
/* 1 when the live screen is already a bare slideshow or a room chip and only
   the chip changed. The flush is the union of the old and new save-under
   rects (the layout panel plus the 8 px bg ring). px NULL skips the bitmap
   check. 0 means the caller rebuilds the layout. */
int pf_render_room_chip(const pf_layout_t *layout, const uint8_t *px, int w, int h);
/* 1 when the last layout was a bare slideshow, so the present can copy
   the panel buffer instead of rotating the logical flush. */
int pf_render_panel_copy(void);
/* 1 when the last pf_render_layout drew a live hold panel. x,y is the
   600x152 panel; the track is its 536x10 fill. 0 if that layout had no
   hold_live. Any pointer may be NULL. */
int pf_render_hold_geom(int *x, int *y, int *track_x, int *track_y,
                        int *track_w, int *track_h);

#ifdef PF_TEST
/* Box y last used for theme.label or theme.value. -1 if not drawn. */
int pf_render_test_theme_y(const char *name);
#endif

#endif
