#ifndef PF_ROOM_CHIP_H
#define PF_ROOM_CHIP_H

/* Live room-chip geometry. Screenshots stay on the layout panel.
   Width of every segment is the one-round advance (pf_type_width_px).
   The design's last-glyph ink stops about 3 px inside that advance;
   the published panels (946, 1157) count the advance. */

#define PF_ROOM_LINES 3
#define PF_ROOM_SEGS 4
#define PF_ROOM_TEXT 128

typedef struct {
    const char *text;
    int style;
} pf_room_seg_t;

typedef struct {
    int n;
    pf_room_seg_t seg[PF_ROOM_SEGS];
} pf_room_line_t;

typedef struct {
    int x, y, w, h;
    int nlines;
    int nseg[PF_ROOM_LINES];
    int seg_x[PF_ROOM_LINES][PF_ROOM_SEGS];
    int baseline[PF_ROOM_LINES];
    int style[PF_ROOM_LINES][PF_ROOM_SEGS];
    char text[PF_ROOM_LINES][PF_ROOM_SEGS][PF_ROOM_TEXT];
    int has_icon;
    int icon_x, icon_y;
} pf_room_geom_t;

/* x0, yb: panel left and bottom. cap: max panel width. reserve: 20c,
   full ascender of "Hbdhkl" and descender of "gjpqy". Copies the strings.
   Over cap, drops room-2 (the date), then ends the album with "…".
   Returns 0, or -1 when there is nothing to measure. */
int pf_room_chip_fit(int x0, int yb, int cap, int has_icon, int reserve,
                     const pf_room_line_t *lines, int nlines, pf_room_geom_t *out);

#endif
