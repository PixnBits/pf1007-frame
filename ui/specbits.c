#include "specbits.h"

int pf_dots_frame(int64_t t_ms) {
    if (t_ms < 0) t_ms = 0;
    return (int)((t_ms / 500) % 3);
}

const char *pf_erase_note(int portrait, int line, int erase) {
    if (!erase) return 0;
    if (!portrait) {
        if (line == 0)
            return "Everything is erased, including photos. Sources must be added again.";
        return "";
    }
    if (line == 0) return "Everything is erased, including photos.";
    return "Sources must be added again.";
}

void pf_caret_place(int field_x, int advance, int ul_x, int ul_w,
                    int *text_x, int *caret_x, int *ellipsis) {
    int tx = field_x;
    int cx = field_x + advance + 2;
    int ell = 0;
    if (ul_w > 8 && advance > ul_w - 8) {
        tx = ul_x + ul_w - 8 - advance;
        cx = ul_x + ul_w - 3;
        ell = 1;
    }
    if (text_x) *text_x = tx;
    if (caret_x) *caret_x = cx;
    if (ellipsis) *ellipsis = ell;
}
