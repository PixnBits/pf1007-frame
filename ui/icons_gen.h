#ifndef PF_ICONS_GEN_H
#define PF_ICONS_GEN_H
#include "lvgl.h"
/* level is the wifi arc count (0-3). Other glyphs ignore it, except shift
   level 1 which is the filled caps-lock arrow. Absent layout level is 255
   and is treated as 3. nas and album return NULL. */
const lv_image_dsc_t *pf_icon_dsc(int icon_id, int size, int level);
#endif
