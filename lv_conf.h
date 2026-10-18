#ifndef LV_CONF_H
#define LV_CONF_H

/* Byte-identical 270 transpose. lv_draw_utils.c calls this instead of the
   naive loop. Screenshot canvases are not rotated, so this does not change
   their pixels. */
#include "rotate270.h"
#define LV_DRAW_ROTATE270_ARGB8888 pf_rotate270_argb8888

#define LV_COLOR_DEPTH 32
#define LV_USE_OS LV_OS_NONE
#define LV_USE_DRAW_SW 1

#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 0
#define LV_USE_ASSERT_MALLOC 0
#define LV_USE_ASSERT_STYLE 0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ 0

#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD 33
#define LV_DPI_DEF 150

#define LV_DRAW_SW_COMPLEX 1
#define LV_DRAW_SW_SUPPORT_RGB565 0
#define LV_DRAW_SW_SUPPORT_RGB888 1
#define LV_DRAW_SW_SUPPORT_XRGB8888 1
#define LV_DRAW_SW_SUPPORT_ARGB8888 1
#define LV_DRAW_SW_SUPPORT_L8 1
#define LV_DRAW_SW_SUPPORT_A8 1
#define LV_DRAW_SW_SUPPORT_RGB565A8 0

#define LV_FONT_FMT_TXT_LARGE 1
#define LV_FONT_MONTSERRAT_8 0
#define LV_FONT_MONTSERRAT_10 0
#define LV_FONT_MONTSERRAT_12 0
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_MONTSERRAT_16 0
#define LV_FONT_MONTSERRAT_18 0
#define LV_FONT_MONTSERRAT_20 0
#define LV_FONT_MONTSERRAT_22 0
#define LV_FONT_MONTSERRAT_24 0
#define LV_FONT_MONTSERRAT_26 0
#define LV_FONT_MONTSERRAT_28 0
#define LV_FONT_MONTSERRAT_30 0
#define LV_FONT_MONTSERRAT_32 0
#define LV_FONT_MONTSERRAT_34 0
#define LV_FONT_MONTSERRAT_36 0
#define LV_FONT_MONTSERRAT_38 0
#define LV_FONT_MONTSERRAT_40 0
#define LV_FONT_MONTSERRAT_42 0
#define LV_FONT_MONTSERRAT_44 0
#define LV_FONT_MONTSERRAT_46 0
#define LV_FONT_MONTSERRAT_48 0
#define LV_FONT_MONTSERRAT_28_COMPRESSED 0
#define LV_FONT_DEJAVU_16_PERSIAN_HEBREW 0
#define LV_FONT_SOURCE_HAN_SANS_SC_14_CJK 0
#define LV_FONT_SOURCE_HAN_SANS_SC_16_CJK 0
#define LV_FONT_UNSCII_8 0
#define LV_FONT_UNSCII_16 0
#define LV_FONT_CUSTOM_DECLARE extern const lv_font_t pf_font_body;
#define LV_FONT_DEFAULT &pf_font_body

#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_SIMPLE 0
#define LV_USE_THEME_MONO 0

#define LV_USE_LABEL 1
#define LV_USE_IMAGE 1
#define LV_USE_BUTTON 0
#define LV_USE_BUTTONMATRIX 0
#define LV_USE_TEXTAREA 0
#define LV_USE_KEYBOARD 0
#define LV_USE_BAR 0
#define LV_USE_SLIDER 0
#define LV_USE_CHECKBOX 0
#define LV_USE_ARC 0
#define LV_USE_ARCLABEL 0
#define LV_USE_ANIMIMG 0
#define LV_USE_SPINNER 0
#define LV_USE_SPINBOX 0
#define LV_USE_SWITCH 0
#define LV_USE_CANVAS 0
#define LV_USE_CHART 0
#define LV_USE_LINE 0
#define LV_USE_TABLE 0
#define LV_USE_LIST 0
#define LV_USE_MENU 0
#define LV_USE_DROPDOWN 0
#define LV_USE_ROLLER 0
#define LV_USE_CALENDAR 0
#define LV_USE_CALENDAR_HEADER_ARROW 0
#define LV_USE_CALENDAR_HEADER_DROPDOWN 0
#define LV_USE_CALENDAR_CHINESE 0
#define LV_USE_LED 0
#define LV_USE_SCALE 0
#define LV_USE_SPAN 0
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_MSGBOX 0
#define LV_USE_TABVIEW 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0
#define LV_USE_LOTTIE 0
#define LV_USE_FREETYPE 0
#define LV_USE_TINY_TTF 0
#define LV_USE_RLE 0
#define LV_USE_SVG 0
#define LV_USE_PNG 0
#define LV_USE_BMP 0
#define LV_USE_JPEG 0
#define LV_USE_GIF 0
#define LV_USE_QRCODE 0
#define LV_USE_SNAPSHOT 0
#define LV_USE_SYSMON 0
#define LV_USE_PROFILER 0
#define LV_USE_MONKEY 0
#define LV_USE_IMGFONT 0
#define LV_USE_OBSERVER 0
#define LV_USE_FILE_EXPLORER 0
#define LV_USE_FRAGMENT 0
#define LV_USE_GRIDNAV 0
#define LV_USE_FLEX 0
#define LV_USE_GRID 0

#if defined(PF_TARGET_SIM)
#define LV_USE_SDL 1
#define LV_SDL_INCLUDE_PATH <SDL2/SDL.h>
#define LV_SDL_ACCELERATED 0
#define LV_SDL_DIRECT_EXIT 1
#else
#define LV_USE_SDL 0
#endif

#if defined(PF_TARGET_FRAME)
#define LV_USE_LINUX_FBDEV 1
/* PARTIAL so a dirty rect flushes itself. 1280 is the physical height:
   800*1280*4 is one frame, and after ROTATION_270 a full logical frame
   (stride 5120, 800 rows) still fits in that buffer as one flush.
   DIRECT plus rotation would rotate the whole screen on the last flush. */
#define LV_LINUX_FBDEV_RENDER_MODE LV_DISPLAY_RENDER_MODE_PARTIAL
#define LV_LINUX_FBDEV_BUFFER_SIZE 1280
#define LV_LINUX_FBDEV_BUFFER_COUNT 1
#define LV_USE_EVDEV 1
#else
#define LV_USE_LINUX_FBDEV 0
#define LV_USE_EVDEV 0
#endif

#define LV_USE_LIBINPUT 0
#define LV_USE_WAYLAND 0
#define LV_USE_X11 0
#define LV_USE_LINUX_DRM 0

#endif
