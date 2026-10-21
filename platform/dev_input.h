#ifndef PF_DEV_INPUT_H
#define PF_DEV_INPUT_H

#include <stddef.h>

/* Layout hit resolution for the dev hook. Not part of the frame link.
   pixel() receives logical x,y of the element center. */

void pf_dev_input_set_pixel(int (*pixel)(int x, int y));
int pf_dev_input_xy(const char *id, int *x, int *y);
int pf_dev_input_tap_id(const char *id);
void pf_dev_input_text(const char *utf8);
int pf_dev_input_key_name(char *dst, size_t cap, unsigned char c);

#endif
