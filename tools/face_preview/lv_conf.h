// LVGL settings for the PC face preview. Only what differs from LVGL's
// defaults is listed; the watch's own settings are in sdkconfig.defaults.
//
// Keep the font and rendering choices the same as the watch's, or a preview
// stops being a preview.
#ifndef LV_CONF_H
#define LV_CONF_H

// 32-bit color, so the PNG is exact. (The watch's panel is 16-bit: smooth
// gradients band slightly more there. Faces are flat color, so it rarely shows.)
#define LV_COLOR_DEPTH 32

// Plain C library memory and strings, as on the watch.
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_USE_OS               LV_OS_NONE
#define LV_DRAW_SW_DRAW_UNIT_CNT 1
#define LV_USE_DRAW_SW_ASM      LV_DRAW_SW_ASM_NONE

// The watch's built-in fonts (theme.h) and the face engine's TrueType renderer.
#define LV_FONT_MONTSERRAT_16   1
#define LV_FONT_MONTSERRAT_24   1
#define LV_FONT_MONTSERRAT_48   1
#define LV_USE_TINY_TTF         1

// LVGL's log stays off, as on the watch. With it on, every icon lookup prints
// "cache not allocated": an icon is not in Jost, tiny_ttf reports that as an
// error, and LVGL then finds it in the fallback font, as intended.
#define LV_USE_LOG              0

#endif
