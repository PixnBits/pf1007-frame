#ifndef PF_SPECBITS_H
#define PF_SPECBITS_H

#include <stdint.h>

/* Busy-dot frame. t=0 is the left dot (frame 1). Advances every 500 ms. */
int pf_dots_frame(int64_t t_ms);

/* Screen 11 "Also erase" copy. line 0 or 1. erase=0 returns NULL (layout text).
   Landscape line 1 is an empty string so a second line is not drawn. */
const char *pf_erase_note(int portrait, int line, int erase);

/* Caret after the advance, or the overflow clamp. *ellipsis is 1 when the
   field is wider than the underline minus 8. caret_x is then underline right-3. */
void pf_caret_place(int field_x, int advance, int ul_x, int ul_w,
                    int *text_x, int *caret_x, int *ellipsis);

#endif
